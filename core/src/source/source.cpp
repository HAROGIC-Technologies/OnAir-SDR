// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include <functional>
#include "dect2/dsp/quant8.h"
#include "dect2/net/netgate.h"
#include "dect2/common/diag.h"
#include "dect2/common/thread_name.h"
#include "dect2/dsp/sample_convert.h"
#include "dect2/engine/mode_synth.h"
#include "dect2/common/stable_random.h"
#include "dect2/source/hamlib_rig.h"
#include "dect2/source/source.h"
#include "native_common.h"
#include "fd_path.h"
#ifndef _WIN32
#include <unistd.h>
#endif
#include "dect2/net/netradio.h"
#include "dect2/source/synth_group.h"
#include "dect2/source/synth_media.h"
#include "dect2/dsp/gen_util.h"
#include "dect2/tv/demo_ts.h"
#include "dect2/dvbt/dvbt_gen.h"
#include "dect2/atsc/atsc_gen.h"
#include "dect2/specan/specan_dsp.h"


#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cerrno>
#include <cstring>
#ifdef _WIN32
#include <windows.h>
#endif
#include <mutex>
#include <random>
#include <thread>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace dect2 {

using Clock = std::chrono::steady_clock;

// ---------------------------------------------------------------- the radios' own settings (source.h)

RadioSetting ppmSetting(double step) {
    RadioSetting r;
    r.type = RadioSetting::Number;
    r.key = "ppm";
    r.label = "Frequency correction";
    r.help = "The radio's clock error in ppm (parts per million): positive when its clock runs fast, so that every signal shows up a little below\n"
             "its real frequency. A dongle without a TCXO is often 20-100 ppm off, a HackRF One up to 20 ppm, a radio with a TCXO about 1 ppm.\n"
             "Find it with a signal of known frequency (a broadcast carrier, a time signal, a GSM/LTE base station). 0 = no correction.";
    r.minV = -200; r.maxV = 200; r.step = step > 0 ? step : 0.1; r.unit = "ppm";
    r.def = "0";
    return r;
}

RadioSetting boolSetting(const std::string& key, const std::string& label, const std::string& help, bool def, bool restart) {
    RadioSetting r;
    r.type = RadioSetting::Bool;
    r.key = key; r.label = label; r.help = help;
    r.def = def ? "1" : "0";
    r.restart = restart;
    return r;
}

RadioSetting choiceSetting(const std::string& key, const std::string& label, const std::string& help, std::vector<std::string> values,
                           std::vector<std::string> names, const std::string& def, bool restart) {
    RadioSetting r;
    r.type = RadioSetting::Choice;
    r.key = key; r.label = label; r.help = help;
    r.values = std::move(values); r.names = std::move(names);
    if (r.names.size() != r.values.size()) r.names = r.values;
    r.def = def;
    r.restart = restart;
    return r;
}

namespace {

// ---------------------------------------------------------------- paced thread base

class PacedSource : public IqSource {
public:
    ~PacedSource() override { stop(); }
    bool start(const TuneSettings& s, IqRing& ring, std::string& err) override {
        ring_ = &ring;
        rate_ = effectiveRate(s);
        if (!prepare(s, err)) return false;
        run_ = true;
        th_ = dect2::namedThread("onair-src", [this] { loop(); });
        return true;
    }
    void stop() override {
        run_ = false;
        if (th_.joinable()) th_.join();
    }
    bool retune(const TuneSettings&, std::string&) override { return true; }
    double sampleRate() const override { return rate_; }

protected:
    virtual double effectiveRate(const TuneSettings& s) { return s.sampleRate; }
    virtual bool prepare(const TuneSettings&, std::string&) { return true; }
    virtual size_t produce(cf32* dst, size_t maxN) = 0; // return samples produced; 0 = end of data
    virtual double pace() { return 1.0; }               // speed relative to the nominal sample rate

    void loop() {
        std::vector<cf32> buf(1 << 15);
        auto t0 = Clock::now();
        uint64_t sent = 0;
        while (run_) {
            size_t n = produce(buf.data(), buf.size());
            if (n == 0) break;
            // Recordings and the synthetic signal are not live: when the receiver cannot keep up (a slow computer) the source waits for it
            // instead of throwing samples away, so playback just runs slower than real time. (Live radios have to drop.)
            while (run_ && ring_->capacity() - ring_->available() < n) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            if (!run_) break;
            ring_->write(buf.data(), n);
            sent += n;
            if (getenv("DECT2_NOPACE")) {   // benchmarks: play as fast as the receiver takes the samples, never overrun the ring
                while (run_ && ring_->available() > (1u << 21)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            auto due = t0 + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(sent / (rate_ * pace())));
            std::this_thread::sleep_until(due);
        }
    }

    IqRing* ring_ = nullptr;
    double rate_ = 0;
    std::atomic<bool> run_{false};
    std::thread th_;
};

// ---------------------------------------------------------------- file

// 64-bit seek: fseek takes a long, 32 bits on Windows, so an offset past 2 GiB wrapped
bool seek64(FILE* f, uint64_t off) {
#ifdef _WIN32
    return _fseeki64(f, (__int64)off, SEEK_SET) == 0;
#else
    return fseeko(f, (off_t)off, SEEK_SET) == 0;
#endif
}

class FileSource : public PacedSource {
public:
    FileSource(std::string path, FileFormat fmt, double rate, bool loop, uint64_t off, uint64_t end, bool be)
        : path_(std::move(path)), fmt_(fmt), fileRate_(rate), loop_(loop), off_(off), end_(end), be_(be) {}
    ~FileSource() override { stop(); }
    void stop() override { PacedSource::stop(); closeFile(); }   // the thread is joined first: it reads f_
    void closeFile() { if (f_) { fclose(f_); f_ = nullptr; } }

protected:
    double effectiveRate(const TuneSettings&) override { return fileRate_; }
    bool prepare(const TuneSettings&, std::string& err) override {
        closeFile();   // a restart without stop() must not leak the old handle
#ifdef _WIN32
        {   // the path is UTF-8 (file dialog): fopen would read it in the ANSI code page and fail on names outside it
            const int n = MultiByteToWideChar(CP_UTF8, 0, path_.c_str(), -1, nullptr, 0);
            std::wstring w(n > 0 ? (size_t)n : 1, L'\0');
            if (n > 0) MultiByteToWideChar(CP_UTF8, 0, path_.c_str(), -1, &w[0], n);
            f_ = n > 0 ? _wfopen(w.c_str(), L"rb") : nullptr;
        }
#else
        const int fdNum = parseFdPath(path_);
        if (fdNum >= 0) {   // a descriptor the host already opened: use a copy of it, never reopen the path (permission denied on Android, #546)
            const int d = dup(fdNum);
            if (d >= 0) { f_ = fdopen(d, "rb"); if (!f_) close(d); else seek64(f_, 0); }
        }
        if (!f_) f_ = fopen(path_.c_str(), "rb");
#endif
        if (!f_) { DIAG_ERROR(759483, "The IQ file %s could not be opened (%s), so the file source stays closed.", path_.c_str(), strerror(errno)); err = "cannot open " + path_ + ": " + strerror(errno); return false; }
        if (off_ && !seek64(f_, off_)) { DIAG_ERROR(859954, "The IQ file %s could not be positioned at its start offset, so the file source stays closed.", path_.c_str()); err = "cannot seek in " + path_; return false; }
        pos_ = off_;
        return true;
    }
    size_t produce(cf32* dst, size_t maxN) override {
        const size_t bps = fmt_ == FileFormat::CF32 ? 8 : (fmt_ == FileFormat::CI16 || fmt_ == FileFormat::CU16) ? 4 : 2;
        raw_.resize(maxN * bps);
        auto rd = [&]() -> size_t {
            size_t want = maxN;
            if (end_) want = (size_t)std::min<uint64_t>(want, pos_ < end_ ? (end_ - pos_) / bps : 0);
            const size_t g = want ? fread(raw_.data(), bps, want, f_) : 0;
            pos_ += (uint64_t)g * bps;
            return g;
        };
        size_t got = rd();
        if (got == 0 && loop_) { seek64(f_, off_); pos_ = off_; got = rd(); }
        // one loop per format (the format switch per sample kept the loops from vectorising); the same arithmetic as before: x / 128 and
        // x / 32768 are exact as multiplications, the cu8 / cu16 divisions are kept as divisions
        const uint8_t* r = raw_.data();
        switch (fmt_) {
        case FileFormat::CS8: convertCs8(reinterpret_cast<const int8_t*>(r), got, dst); break;
        case FileFormat::CU8: convertCu8(r, got, dst, 127.5f, 127.5f); break;
        case FileFormat::CF32:
            if (!be_) { memcpy(dst, r, got * 8); break; }
            for (size_t i = 0; i < got; i++) {
                uint32_t u[2]; memcpy(u, &r[8 * i], 8);
                for (auto& x : u) x = ((x >> 24) | ((x >> 8) & 0xFF00u) | ((x << 8) & 0xFF0000u) | (x << 24));
                float v[2]; memcpy(v, u, 8); dst[i] = cf32(v[0], v[1]);
            }
            break;
        case FileFormat::CI16: case FileFormat::CU16:
            if (fmt_ == FileFormat::CI16 && !be_) {
                std::vector<int16_t>& s = s16_;
                s.resize(got * 2);
                memcpy(s.data(), r, got * 4);
                convertCs16(s.data(), got, dst, 1.0f / 32768);
                break;
            }
            for (size_t i = 0; i < got; i++) {
                uint16_t u[2]; memcpy(u, &r[4 * i], 4);
                if (be_) for (auto& x : u) x = (uint16_t)((x >> 8) | (x << 8));
                if (fmt_ == FileFormat::CI16) dst[i] = cf32((int16_t)u[0] / 32768.0f, (int16_t)u[1] / 32768.0f);
                else dst[i] = cf32((u[0] - 32767.5f) / 32767.5f, (u[1] - 32767.5f) / 32767.5f);
            }
            break;
        }
        return got;
    }

private:
    std::string path_;
    FileFormat fmt_;
    double fileRate_;
    bool loop_;
    uint64_t off_ = 0, end_ = 0, pos_ = 0;
    bool be_ = false;
    FILE* f_ = nullptr;
    std::vector<uint8_t> raw_;
    std::vector<int16_t> s16_;   // ci16 samples, aligned for the conversion
};

// ---------------------------------------------------------------- synthetic DVB-T2-like signal (and the test signals of the other modes, see mode_synth.h)

class SyntheticSource : public PacedSource {
public:
    ~SyntheticSource() override { stop(); }

    bool retune(const TuneSettings& s, std::string&) override {
        std::lock_guard<std::mutex> lk(mu_);
        cfg_ = s.synth;
        gainDb_ = s.lnaDb + s.vgaDb + (s.ampOn ? 14 : 0);
        regen_ = true;
        return true;
    }

protected:
    double pace() override { std::lock_guard<std::mutex> lk(mu_); return cfg_.pace > 0.01 ? cfg_.pace : 1.0; }
    double effectiveRate(const TuneSettings& s) override { if (s.synth.mode >= 4) return s.sampleRate > 0 ? s.sampleRate : 2e6; return s.synth.atsc ? (s.sampleRate > 0 && s.sampleRate < 12e6 ? s.sampleRate : 8e6) : nativeRateHz(s.signalBwMhz()); }   // (the test signal of DVB-T2 / DVB-T is made at the channel's native rate; a custom capture width is the radio's)
    bool prepare(const TuneSettings& s, std::string&) override {
        cfg_ = s.synth;
        gainDb_ = s.lnaDb + s.vgaDb + (s.ampOn ? 14 : 0);
        regen_ = true;
        return true;
    }

    size_t produceMode(cf32* dst, size_t maxN) {   // the test signal of a mode added after FM
        if (regen_ || !ms_ || msMode_ != cfg_.mode) {
            SynthMediaScope media(cfg_);   // Synthetic content: the picture and sound of the user's files (synth_media.h), built-in when none
            ms_ = makeModeSynth(cfg_.mode, cfg_, rate_);
            msMode_ = cfg_.mode;
            regen_ = false;
            if (!ms_) log_("no built-in test signal for this mode yet: the source sends silence");
        }
        if (!ms_) { std::fill(dst, dst + maxN, cf32(0.f, 0.f)); return maxN; }
        ms_->generate(dst, maxN);
        const float g = cfg_.gainModel ? (float)std::pow(10.0, (gainDb_ - 62) / 20.0) : 1.f;
        quant8(dst, maxN, g);
        return maxN;
    }
    static void log_(const char* m) { if (getenv("DECT2_DEBUG")) fprintf(stderr, "%s\n", m); }

    size_t produce(cf32* dst, size_t maxN) override {
        std::lock_guard<std::mutex> lk(mu_);
        if (cfg_.mode >= 4) return produceMode(dst, maxN);
        if (cfg_.atsc) {
            if (regen_ || !agen_) {
                atsc::ChannelConfig cc;
                cc.snrDb = cfg_.snrDb; cc.cfoHz = cfg_.cfoHz; cc.sroPpm = cfg_.sroPpm;
                if (cfg_.echoDb > 0) cc.echoes.push_back({cfg_.echoDelay / rate_ * 1e6, -cfg_.echoDb, 0});
                SynthMediaScope media(cfg_);
                agen_ = std::make_unique<atsc::Generator>(cfg_.demoTv || SynthMediaScope::current() ? demoTsSource(19.39e6) : dvbt::testTsSource(), cc, rate_);
                regen_ = false;
            }
            atmp_.clear();
            agen_->generate(maxN, atmp_);
            const float g = 0.22f / 6.7f * (cfg_.gainModel ? (float)std::pow(10.0, (gainDb_ - 62) / 20.0) : 1.f);   // the 8-VSB signal has an rms of about 6.7 units
            std::copy_n(atmp_.begin(), maxN, dst);
            quant8(dst, maxN, g);
            return maxN;
        }
        if (regen_) {
            SynthMediaScope media(cfg_);
            const bool withMedia = SynthMediaScope::current() != nullptr;
            if (cfg_.dvbt) {
                dvbt::Params tp;
                tp.mode = cfg_.dvbtMode; tp.guard = cfg_.dvbtGuard; tp.mod = cfg_.dvbtMod; tp.crHp = tp.crLp = cfg_.dvbtRate;
                tgen_ = std::make_unique<dvbt::Generator>(tp, cfg_.demoTv || withMedia ? demoTsSource(dvbt::netBitrate(tp, 64e6 / 7)) : dvbt::testTsSource());
                gen_.reset();
            } else if (withMedia) {   // DVB-T2: PLP 0 carries the transport stream made from the user's files, as the transmitter's does
                TxParams tp = cfg_.tx;
                tp.payload = true;
                auto ts = std::make_shared<std::function<void(uint8_t*)>>();   // the padding needs the bit rate, which the generator knows once built
                tp.tsSource = [ts](uint8_t* pk) { (*ts)(pk); };
                gen_ = std::make_unique<T2Generator>(tp);
                const double br = gen_->tsBitrate(rate_);
                *ts = demoTsSource(br > 1e6 ? br : 20e6);
                tgen_.reset();
            } else { gen_ = std::make_unique<T2Generator>(cfg_.tx); tgen_.reset(); }
            sbuf_.assign(4, cf32(0, 0));
            pos_ = 1;
            regen_ = false;
            delay_.assign(8192, cf32(0, 0));
            dpos_ = 0;
        }
        const double step = 1.0 + cfg_.sroPpm * 1e-6;
        const double nsig = std::pow(10.0, -cfg_.snrDb / 20.0) / std::sqrt(2.0);
        const float ea = cfg_.echoDb > 0 ? (float)std::pow(10.0, -cfg_.echoDb / 20.0) : 0.f;
        const int ed = std::min<int>(std::max(1, cfg_.echoDelay), (int)delay_.size() - 1);
        const double dph = 2 * M_PI * cfg_.cfoHz / rate_;
        // noise from a table and the carrier offset as an oscillator recurrence: dect2::normal_distribution and sin/cos per sample cost more than the generator
        nz_.assign(maxN, cf32(0, 0));
        noise_.add(nz_.data(), maxN, (float)nsig);
        cf32 osc = cf32((float)std::cos(phase_), (float)std::sin(phase_));
        const cf32 oscStep = cf32((float)std::cos(dph), (float)std::sin(dph));
        const float gain = 0.25f * (cfg_.gainModel ? (float)std::pow(10.0, (gainDb_ - 62) / 20.0) : 1.f); // leave ADC headroom: OFDM peak/rms is ~12 dB
        for (size_t i = 0; i < maxN; i++) {
            size_t i0 = (size_t)pos_;
            while (sbuf_.size() < i0 + 4) {
                if (tgen_) tgen_->nextSymbol(frame_); else gen_->nextFrame(frame_);
                sbuf_.insert(sbuf_.end(), frame_.begin(), frame_.end());
            }
            cf32 v;
            if (cfg_.sroPpm == 0) v = sbuf_[i0];
            else { // 4-point Lagrange interpolation
                float f = (float)(pos_ - i0);
                cf32 a = sbuf_[i0 - 1], b = sbuf_[i0], c = sbuf_[i0 + 1], d = sbuf_[i0 + 2];
                float w0 = -f * (f - 1) * (f - 2) / 6, w1 = (f + 1) * (f - 1) * (f - 2) / 2,
                      w2 = -(f + 1) * f * (f - 2) / 2, w3 = (f + 1) * f * (f - 1) / 6;
                v = a * w0 + b * w1 + c * w2 + d * w3;
            }
            pos_ += step;
            delay_[dpos_ & 8191] = v;
            if (ea > 0) v += ea * delay_[(dpos_ - ed) & 8191];
            dpos_++;
            phase_ += dph;
            if (phase_ > M_PI) phase_ -= 2 * M_PI;
            if (phase_ < -M_PI) phase_ += 2 * M_PI;
            if ((i & 255) == 255) osc = cf32((float)std::cos(phase_), (float)std::sin(phase_));   // back on the exact phase
            else osc *= oscStep;
            v *= osc;
            dst[i] = v + nz_[i];
        }
        quant8(dst, maxN, gain);   // 8-bit ADC, like the HackRF
        size_t drop = (size_t)pos_ - 2;
        if (drop > 0 && drop < sbuf_.size()) {
            sbuf_.erase(sbuf_.begin(), sbuf_.begin() + drop);
            pos_ -= drop;
        }
        return maxN;
    }

private:
    std::unique_ptr<atsc::Generator> agen_;
    std::unique_ptr<ModeSynth> ms_;
    int msMode_ = 0;
    std::vector<cf32> atmp_;
    std::mutex mu_;
    SynthConfig cfg_;
    bool regen_ = true;
    std::unique_ptr<T2Generator> gen_;
    std::unique_ptr<dvbt::Generator> tgen_;
    std::vector<cf32> sbuf_, frame_, delay_;
    double pos_ = 1, phase_ = 0;
    size_t dpos_ = 0;
    genutil::NoiseSource noise_{99};
    std::vector<cf32> nz_;
    int gainDb_ = 62;
};

} // namespace

// ---------------------------------------------------------------- public API

std::vector<DeviceInfo> listHackrfDevices(std::string& err) {
    (void)err;
    return {};
}

#ifdef DECT2_HAVE_SOAPY
std::unique_ptr<IqSource> makeSoapySource(const DeviceInfo& d);
#else
bool soapySupported() { return false; }
std::vector<DeviceInfo> listSoapyDevices(std::string&) { return {}; }
bool soapyLearnRanges(DeviceInfo&) { return false; }
bool probeSoapyRanges(const DeviceInfo&) { return false; }
#endif

static std::atomic<bool> gNetDiscovery{false};
void setNetworkDiscovery(bool on) { gNetDiscovery = on; }
bool networkDiscovery() { return gNetDiscovery.load(); }

static std::mutex gUhdArgsMu;
static std::string gUhdArgs;
void setUhdExtraArgs(const std::string& args) { std::lock_guard<std::mutex> lk(gUhdArgsMu); gUhdArgs = args; }
std::string uhdExtraArgs() { std::lock_guard<std::mutex> lk(gUhdArgsMu); return gUhdArgs; }

std::string soapyLocalEnumerateArgs(const std::string& module) {
    // modules whose find() contacts the network: SoapyRemote (SSDP / mDNS server search, then every server's radios), SoapyPlutoSDR (libiio's
    // "ip" scan and ip:pluto.local; the native PlutoSDR driver lists the USB boards), SoapyRedPitaya (connects to its default address),
    // SoapyHPSDR and SoapyNetSDR (UDP discovery broadcasts), SoapyIris (network discovery)
    static const char* const kNet[] = {"remote", "plutosdr", "redpitaya", "hpsdr", "netsdr", "iris"};
    for (const char* n : kNet) if (module == n) return "";
    if (module == "uhd") return "driver=uhd,type=b200";   // UHD broadcasts for network USRPs unless the hint names the USB family
    return "driver=" + module;
}

static std::mutex gHiddenMu;
static std::vector<std::string> gHidden;
void setHiddenRadios(const std::vector<std::string>& names) { std::lock_guard<std::mutex> lk(gHiddenMu); gHidden = names; }
std::vector<std::string> hiddenRadios() { std::lock_guard<std::mutex> lk(gHiddenMu); return gHidden; }

std::vector<DeviceInfo> listRadios(std::string& err) {
    std::vector<DeviceInfo> out = listNativeDevices(err);
    const auto hidden = hiddenRadios();
    out.erase(std::remove_if(out.begin(), out.end(), [&](const DeviceInfo& d) {
        return d.kind != DeviceInfo::Native || d.board != "harogic" ||
            std::find(hidden.begin(), hidden.end(), d.name) != hidden.end();
    }), out.end());
    return out;
}

static std::function<std::unique_ptr<IqSource>(const DeviceInfo&)> g_testSourceFactory;
void setTestSourceFactory(std::function<std::unique_ptr<IqSource>(const DeviceInfo&)> f) { g_testSourceFactory = std::move(f); }

std::unique_ptr<IqSource> makeSource(const DeviceInfo& d) {
    if (g_testSourceFactory) if (auto t = g_testSourceFactory(d)) return t;   // tests: a fake radio that records what it is asked for
    if (!d.canReceive) return nullptr;
    switch (d.kind) {
    case DeviceInfo::Native: return makeNativeSource(d);
    case DeviceInfo::Synthetic: return std::make_unique<SyntheticSource>();
    case DeviceInfo::Audio: return makeAudioSource(d);
    default: return nullptr;
    }
}

// The transmit path of a radio: HackRF (OnAir's own USB driver), the PlutoSDR (libiio) and SoapySDR radios with a transmit channel;
// nullptr for every other radio, files and the test signal.
#ifdef DECT2_HAVE_SOAPY
std::unique_ptr<TxSink> makeSoapyTxSink(const DeviceInfo& d);
#endif
std::unique_ptr<TxSink> makeTxSink(const DeviceInfo& d) {
    (void)d;
    return nullptr;
}

// "iqdatIQ.bin": the file AOR's Linux recorder (ariq_rcv) writes for the AR5700D / AR2300 / AR5001D / AR6000 I/Q output: float32 I/Q pairs at 1.125 Msps
static bool isAorIqName(const std::string& path) {
    std::string n = path.substr(path.find_last_of("/\\") == std::string::npos ? 0 : path.find_last_of("/\\") + 1);
    for (auto& c : n) c = (char)tolower((unsigned char)c);
    return n.rfind("iqdatiq", 0) == 0 && n.size() > 4 && n.compare(n.size() - 4, 4, ".bin") == 0;
}

// By the extension (any case); a name that says nothing (.iq, .raw, .bin, .dat) may carry the format as a word ("..._cs16.iq", gqrx's "_fc.raw")
FileFormat guessFormat(const std::string& path) {
    std::string n = path.substr(path.find_last_of("/\\") == std::string::npos ? 0 : path.find_last_of("/\\") + 1);
    for (auto& c : n) c = (char)tolower((unsigned char)c);
    const size_t dot = n.find_last_of('.');
    const std::string ext = dot == std::string::npos ? std::string() : n.substr(dot + 1);
    auto byWord = [](const std::string& w, FileFormat& f) {
        if (w == "cu8" || w == "u8") f = FileFormat::CU8;
        else if (w == "cs8" || w == "ci8" || w == "sc8" || w == "s8") f = FileFormat::CS8;
        else if (w == "cs16" || w == "ci16" || w == "sc16" || w == "s16" || w == "c16") f = FileFormat::CI16;
        else if (w == "cu16") f = FileFormat::CU16;
        else if (w == "cf32" || w == "fc32" || w == "cfile" || w == "fc") f = FileFormat::CF32;
        else return false;
        return true;
    };
    FileFormat f = FileFormat::CS8;
    if (ext != "fc" && byWord(ext, f)) return f;
    if (isAorIqName(path)) return FileFormat::CF32;   // AOR's ariq_rcv writes float32 I/Q
    size_t end = dot == std::string::npos ? n.size() : dot;
    while (end > 0) {   // the words of the name, last first
        const size_t cut = n.find_last_of("_-. ", end - 1);
        const size_t from = cut == std::string::npos ? 0 : cut + 1;
        if (byWord(n.substr(from, end - from), f)) return f;
        end = cut == std::string::npos ? 0 : cut;
    }
    return FileFormat::CS8;
}

double guessSampleRate(const std::string& path) {
    if (isAorIqName(path)) return 1.125e6;
    std::string n = path;
    for (auto& c : n) c = (char)tolower((unsigned char)c);
    size_t p = n.find("msps");
    if (p == std::string::npos || p == 0) return 0;
    size_t b = p;
    while (b > 0 && (isdigit((unsigned char)n[b - 1]) || n[b - 1] == '.')) b--;
    if (b == p) return 0;
    const double v = atof(n.substr(b, p - b).c_str());
    return v >= 0.5 && v <= 100 ? v * 1e6 : 0;
}

std::unique_ptr<IqSource> makeFileSource(const std::string& path, FileFormat fmt, double sampleRate, bool loop, uint64_t off, uint64_t end, bool be) {
    return std::make_unique<FileSource>(path, fmt, sampleRate, loop, off, end, be);
}

} // namespace dect2
