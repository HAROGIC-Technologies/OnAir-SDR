// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Radios on the network that the user adds by address: see netradio.h
#include "tcp_client.h"
#include "../source/native_common.h"
#include "dect2/net/netradio.h"
#include "dect2/net/net_proto.h"
#include "dect2/net/kiwisdr.h"
#include "dect2/net/openwebrx.h"
#include "dect2/net/onair_client.h"
#include <algorithm>
#include <cstring>
#include <chrono>
#include <map>
#include <mutex>
#include <thread>
#ifdef DECT2_HAVE_SOAPY
#include <SoapySDR/Device.hpp>
#include <SoapySDR/Registry.hpp>
#endif
#include "dect2/common/str.h"   // (also without SoapySDR)

namespace dect2 {

#ifdef DECT2_HAVE_SOAPY
DeviceInfo soapyDeviceFor(const std::string& args, const std::string& board, const std::string& name);   // source_soapy.cpp
std::vector<DeviceInfo> soapyAntennaEntries(const DeviceInfo& d);   // source_soapy.cpp
// the radio, then one more entry per antenna input once the radio has been started (#619)
static void pushSoapy(std::vector<DeviceInfo>& out, DeviceInfo d) {
    const std::vector<DeviceInfo> ant = soapyAntennaEntries(d);
    out.push_back(std::move(d));
    for (const auto& e : ant) out.push_back(e);
}
#endif

namespace {
std::mutex gNetMu;
std::vector<NetRadio> gNet;

// the host as typed: no spaces, no "ip:" (a Pluto's libiio URI), no "tcp://" (a SoapyRemote URL)
std::string cleanHost(std::string h) { return netp::cleanHost(h); }
std::string hostPort(const std::string& host, int port) {
    return (host.find(':') != std::string::npos ? "[" + host + "]" : host) + ":" + std::to_string(port);
}
} // namespace

// the type tables and the settings text of the list are in net_proto.h (C++ or the Rust crate onair_net)
const char* netRadioTypeName(NetRadio::Type t) {
    static const std::string names[15] = {netp::radioTypeName(0), netp::radioTypeName(1), netp::radioTypeName(2), netp::radioTypeName(3), netp::radioTypeName(4), netp::radioTypeName(5), netp::radioTypeName(6), netp::radioTypeName(7), netp::radioTypeName(8), netp::radioTypeName(9), netp::radioTypeName(10), netp::radioTypeName(11), netp::radioTypeName(12), netp::radioTypeName(13), netp::radioTypeName(14)};
    return names[(unsigned)t < 15 ? (unsigned)t : 1].c_str();
}
int netRadioDefaultPort(NetRadio::Type t) { return netp::radioDefaultPort((uint32_t)t); }
const char* netRadioDefaultHost(NetRadio::Type t) {
    static const std::string pluto = netp::radioDefaultHost(0);
    static const std::string udp = netp::radioDefaultHost((uint32_t)NetRadio::IqStreamUdp);   // this computer only by default (type 0.0.0.0 to listen on every interface)
    return t == NetRadio::Pluto ? pluto.c_str() : t == NetRadio::IqStreamUdp ? udp.c_str() : "";
}
int netRadioPort(const NetRadio& r) { return netp::radioPort((uint32_t)r.type, r.port); }

std::string netRadiosToString(const std::vector<NetRadio>& v) {
    std::vector<netp::Radio> in;
    for (const auto& r : v) { netp::Radio x; x.kind = (uint32_t)r.type; x.host = r.host; x.port = r.port; x.remote = r.remote; in.push_back(std::move(x)); }
    return netp::radiosToString(in);
}

std::vector<NetRadio> netRadiosFromString(const std::string& s) {
    std::vector<NetRadio> v;
    for (const auto& x : netp::radiosFromString(s)) {
        NetRadio r;
        r.type = (NetRadio::Type)x.kind;
        r.host = x.host; r.port = x.port; r.remote = x.remote;
        v.push_back(std::move(r));
    }
    return v;
}

void setNetworkRadios(const std::vector<NetRadio>& v) { std::lock_guard<std::mutex> lk(gNetMu); gNet = v; }
std::vector<NetRadio> networkRadios() { std::lock_guard<std::mutex> lk(gNetMu); return gNet; }

namespace {
// A Pluto's libiio URI: "ip:host", with ":port" only when one was given
std::string plutoUri(const NetRadio& r) {
    const std::string h = cleanHost(r.host);
    return "ip:" + (r.port > 0 ? hostPort(h, r.port) : h);
}
std::string trimWs(const std::string& v) { return dect2::str::trimChars(v, " \t"); }
std::string lower(std::string v) { return dect2::str::lower(std::move(v)); }
// SoapyRemote's own network timeout is 100 ms (connect, and the wait for the server to answer the log connection). A server that is slow
// to answer (a small computer, a busy one, a server that is still probing its radios) makes the client give up and drop the connection:
// the server logs "handlerLoop() FAIL: SoapyRPCUnpacker::recv(header)" and the client sees no radios (issue #84). A few seconds
// cost nothing when the server is quick.
constexpr const char* kRemoteTimeout = ",remote:timeout=5000000";
std::string remoteBase(const NetRadio& r) { return "driver=remote,remote=tcp://" + hostPort(cleanHost(r.host), netRadioPort(r)) + kRemoteTimeout; }

std::mutex gEnumMu;
SoapyEnumerateFn gEnum = nullptr;
struct Offered { std::chrono::steady_clock::time_point at; std::vector<RemoteSoapyDevice> all; };
std::map<std::string, Offered> gOffered;   // by the server's "host:port"

std::vector<std::map<std::string, std::string>> defaultEnumerate(const std::string& args) {
    std::vector<std::map<std::string, std::string>> out;
#ifdef DECT2_HAVE_SOAPY
    try { for (const auto& kw : SoapySDR::Device::enumerate(args)) { std::map<std::string, std::string> m; for (const auto& e : kw) m[e.first] = e.second; out.push_back(std::move(m)); } } catch (...) {}
#else
    (void)args;
#endif
    return out;
}
std::string soapyArgs(const NetRadio& r);
int gRemoteModule = -1;   // tests: 0 = the client module is missing, 1 = present, -1 = ask SoapySDR
} // namespace

void setSoapyRemoteModuleOverride(int v) { std::lock_guard<std::mutex> lk(gEnumMu); gRemoteModule = v; }

// SoapySDR opens "driver=remote" only when SoapyRemote's client module (remoteSupport) is installed next to the library: it
// registers a "remote" driver. Without it SoapySDR says only "no match", which tells a user nothing (issue #84).
bool soapyRemoteModuleAvailable() {
    {
        std::lock_guard<std::mutex> lk(gEnumMu);
        if (gRemoteModule >= 0) return gRemoteModule == 1;
        if (gEnum) return true;   // a replaced enumerator is a test's fake server: nothing to install
    }
#ifdef DECT2_HAVE_SOAPY
    try { return SoapySDR::Registry::listFindFunctions().count("remote") > 0; } catch (...) { return false; }
#else
    return false;
#endif
}

// What is missing and what to do about it, for the platform OnAir runs on (0 Windows, 1 macOS, 2 Linux and others; -1 = this one).
// Windows and macOS packages carry the module themselves, so there it means a damaged installation, not something to install.
const char* soapyRemoteModuleHelpFor(int platform) {
    if (platform < 0) {
#if defined(_WIN32)
        platform = 0;
#elif defined(__APPLE__)
        platform = 1;
#else
        platform = 2;
#endif
    }
    if (platform == 0)
        return "The SoapyRemote module is missing from this installation of OnAir SDR, so it cannot reach a remote radio. Reinstall OnAir SDR, and please report it if it happens again. "
               "The radio's computer must run SoapySDRServer --bind.";
    if (platform == 1)
        return "The SoapyRemote module is missing from this installation of OnAir SDR, so it cannot reach a remote radio. Reinstall OnAir SDR (or run brew install soapyremote), and please report it if it happens again. "
               "The radio's computer must run SoapySDRServer --bind.";
    return "SoapySDR here has no SoapyRemote client module, so it cannot reach a remote radio. Install it (Debian/Ubuntu: sudo apt install soapysdr-module-remote; "
           "other systems: github.com/pothosware/SoapyRemote), then restart OnAir SDR. The radio's computer must run SoapySDRServer --bind.";
}

const char* soapyRemoteModuleHelp() { return soapyRemoteModuleHelpFor(-1); }

std::string soapyRemoteArgs(const NetRadio& r) {
    std::string a = remoteBase(r);
    size_t pos = 0;
    while (pos <= r.remote.size()) {
        size_t e = r.remote.find(',', pos);
        if (e == std::string::npos) e = r.remote.size();
        const std::string kv = trimWs(r.remote.substr(pos, e - pos));
        pos = e + 1;
        if (kv.empty()) continue;
        a += kv.find('=') == std::string::npos ? ",remote:driver=" + kv : ",remote:" + kv;
    }
    return a;
}
namespace { std::string soapyArgs(const NetRadio& r) { return soapyRemoteArgs(r); } }

std::vector<RemoteSoapyDevice> soapyRemoteOffers(const std::vector<std::map<std::string, std::string>>& kwargs, bool includeAudio) {
    std::vector<RemoteSoapyDevice> out;
    auto get = [](const std::map<std::string, std::string>& m, const char* k) {
        const auto it = m.find(std::string("remote:") + k);
        if (it != m.end()) return it->second;
        const auto i2 = m.find(k);
        return i2 == m.end() ? std::string() : i2->second;
    };
    for (const auto& m : kwargs) {
        RemoteSoapyDevice d;
        d.driver = get(m, "driver"); d.serial = get(m, "serial"); d.label = get(m, "label");
        if (d.driver.empty() || d.driver == "remote") continue;
        if (!includeAudio && lower(d.driver) == "audio") continue;
        out.push_back(d);
    }
    return out;
}

void setSoapyEnumerator(SoapyEnumerateFn fn) { std::lock_guard<std::mutex> lk(gEnumMu); gEnum = fn; gOffered.clear(); }

std::vector<RemoteSoapyDevice> soapyRemoteList(const NetRadio& r, bool includeAudio) {
    const std::string key = hostPort(cleanHost(r.host), netRadioPort(r));
    SoapyEnumerateFn fn;
    {
        std::lock_guard<std::mutex> lk(gEnumMu);
        fn = gEnum;
        const auto it = gOffered.find(key);
        if (it != gOffered.end() && std::chrono::steady_clock::now() - it->second.at < std::chrono::seconds(60)) {
            std::vector<RemoteSoapyDevice> v;
            for (const auto& d : it->second.all) if (includeAudio || lower(d.driver) != "audio") v.push_back(d);
            return v;
        }
    }
    const auto kw = (fn ? fn : defaultEnumerate)(remoteBase(r));
    Offered o;
    o.at = std::chrono::steady_clock::now();
    o.all = soapyRemoteOffers(kw, true);
    {
        std::lock_guard<std::mutex> lk(gEnumMu);
        gOffered[key] = o;
    }
    return soapyRemoteOffers(kw, includeAudio);
}

std::string soapyRemoteFailureHelp(const std::string& args) {
    const size_t p = args.find("remote=tcp://");
    if (args.find("driver=remote") == std::string::npos || p == std::string::npos) return "";
    const size_t e = args.find(',', p);
    const std::string key = args.substr(p + 13, e == std::string::npos ? std::string::npos : e - p - 13);
    std::vector<RemoteSoapyDevice> all;
    {
        std::lock_guard<std::mutex> lk(gEnumMu);
        const auto it = gOffered.find(key);
        if (it != gOffered.end()) all = it->second.all;
    }
    if (!soapyRemoteModuleAvailable()) return soapyRemoteModuleHelp();
    std::string s = "The SoapyRemote server " + key + " did not give OnAir SDR a radio. ";
    if (all.empty()) return s + "It lists no radios: check that SoapySDRServer runs there and that the radio's SoapySDR module (for example mirisdr or sdrplay) is installed on that computer, then pick the radio, or type its driver in the Remote driver box.";
    std::string pick;
    for (const auto& d : all) if (lower(d.driver) != "audio") { pick = d.driver; break; }
    s += "It offers:";
    for (const auto& d : all) s += " " + d.driver + (d.label.empty() && d.serial.empty() ? "" : " (" + (d.label.empty() ? d.serial : d.label) + ")") + ";";
    s += " pick the radio in the list, or type its driver ";
    if (!pick.empty()) s += "(for example " + pick + ") ";
    return s + "in the Remote driver box. A sound card (audio) is not a radio.";
}

std::string netRadioHostPort(const NetRadio& r) { return hostPort(cleanHost(r.host), netRadioPort(r)); }

// An OnAir server: the engine runs onair_client.h in place of a radio (Engine::start, board "onair-server"); the server's own radio decides
// the ranges, so they are wide here, and the gain goes over as asked.
static DeviceInfo onairServerDevice(const std::string& host, int port) {
    DeviceInfo d;
    d.kind = DeviceInfo::Native;
    d.board = "onair-server";
    d.nativeArgs = hostPort(host, port);
    d.serial = d.nativeArgs;
    d.name = "OnAir server " + d.nativeArgs + " (network, no IQ)";
    d.minRateHz = 1e3; d.maxRateHz = 120e6;
    d.minFreqHz = 0; d.maxFreqHz = 7.25e9;
    d.gainMinDb = 0; d.gainMaxDb = 116;
    d.gainNote = "sent to the server, which applies it to its own radio";
    return d;
}

std::string netRadioDeviceName(const NetRadio& r) {
    return "Network radio " + hostPort(cleanHost(r.host), netRadioPort(r));
}

// The device list is built on the UI thread: the slow network look-up (up to the 5 s remote timeout) runs on a worker, and the
// list shows the cached answer, or the plain entry until the worker has one (Rescan then shows the radios).
static std::vector<RemoteSoapyDevice> soapyRemoteListNoBlock(const NetRadio& r) {
    const std::string key = hostPort(cleanHost(r.host), netRadioPort(r));
    bool injected, cached = false;
    std::vector<RemoteSoapyDevice> v;
    {
        std::lock_guard<std::mutex> lk(gEnumMu);
        injected = gEnum != nullptr;   // tests inject an instant enumerate: stay synchronous
        const auto it = gOffered.find(key);
        if (it != gOffered.end() && std::chrono::steady_clock::now() - it->second.at < std::chrono::seconds(60)) {
            cached = true;
            for (const auto& d : it->second.all) if (lower(d.driver) != "audio") v.push_back(d);
        }
    }
    if (injected) return soapyRemoteList(r);
    if (cached) return v;
    static std::mutex fm; static std::map<std::string, bool> flying;
    { std::lock_guard<std::mutex> fl(fm); if (flying[key]) return {}; flying[key] = true; }
    std::thread([r, key] { try { soapyRemoteList(r); } catch (...) {} std::lock_guard<std::mutex> fl(fm); flying[key] = false; }).detach();
    return {};
}

std::vector<DeviceInfo> onAirTxDevices() {
    std::vector<DeviceInfo> out;
    for (const bool udp : {true, false}) {
        DeviceInfo d = native::iqStreamDevice("127.0.0.1", 7355, udp, "");   // 7355 = kTxNetPort (tx_iqstream.h)
        d.name = udp ? "OnAir SDR TX (UDP)" : "OnAir SDR TX (TCP)";
        out.push_back(d);
    }
    return out;
}

bool isOnAirTxDevice(const DeviceInfo& d) {
    for (const DeviceInfo& t : onAirTxDevices()) if (t.kind == d.kind && t.board == d.board && t.nativeArgs == d.nativeArgs) return true;
    return false;
}

bool parseShareLink(const std::string& text, NetRadio& r) {
    static const std::string pre = "rtltcp://";
    const std::string t = trimWs(text);
    if (t.compare(0, pre.size(), pre) != 0) return false;
    const size_t hash = t.find('#');
    const std::string hp = t.substr(pre.size(), hash == std::string::npos ? std::string::npos : hash - pre.size());
    const size_t colon = hp.rfind(':');
    if (hp.empty() || colon == std::string::npos || colon == 0 || colon + 1 >= hp.size()) return false;
    const std::string ps = hp.substr(colon + 1);
    if (ps.size() > 5 || ps.find_first_not_of("0123456789") != std::string::npos) return false;
    const int port = atoi(ps.c_str());
    if (port < 1 || port > 65535) return false;
    r.type = NetRadio::RtlTcp;
    r.host = hp.substr(0, colon);
    r.port = port;
    r.remote = hash == std::string::npos ? std::string() : t.substr(hash + 1);
    return true;
}
std::string makeShareLink(const std::string& host, int port, const std::string& token) {
    return "rtltcp://" + host + ":" + std::to_string(port) + (token.empty() ? "" : "#" + token);
}

std::vector<DeviceInfo> netRadioDevices(const std::vector<NetRadio>& v) {
    (void)v;
    return {};
}

// An rtl_tcp server talks first; a web server (the OnAir server's page and remote-control port) stays quiet until asked.
static bool portAnswersHttp(const std::string& host, int port, int timeoutMs) {
    std::string e;
    const sock_t s = tcpConnect(host, port, timeoutMs, e);
    if (s == kBadSock) return false;
    sockRecvTimeout(s, timeoutMs);
    static const char req[] = "GET / HTTP/1.0\r\n\r\n";
    bool http = false;
    if (sockSendAll(s, req, sizeof req - 1)) {
        char b[5] = {0};
        http = sockRecvAll(s, b, 5) && std::memcmp(b, "HTTP/", 5) == 0;
    }
    sockShutdown(s);
    sockClose(s);
    return http;
}

static std::string httpNotRtlTcpHelp(const std::string& host, int port) {
    const std::string hp = hostPort(host, port);
    return hp + " is the OnAir SDR server's web page and remote-control port, not the rtl_tcp share. Start the server with --share-rtltcp "
           "and use the share port it prints (1234 unless you changed it), or open " + hp + " in a browser: http://" + hp + "/?token=<your token>";
}

bool probeNetRadio(const NetRadio& r, int timeoutMs, std::string& err) {
    (void)r;
    (void)timeoutMs;
    err = "Use HAROGIC ETH in the Source panel and click Connect.";
    return false;
}

} // namespace dect2
