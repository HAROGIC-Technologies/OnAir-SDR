// SPDX-License-Identifier: GPL-3.0-or-later

#include "native_common.h"
#include "htra_api.h"
#include "dect2/source/harogic.h"
#include "dect2/engine/device_claims.h"
#include <map>
#include <set>

namespace dect2 {
namespace native {
namespace {

struct HarogicApi {
    DynLib lib;

    decltype(&::Device_Open) Open = nullptr;
    decltype(&::Device_Close) Close = nullptr;
    decltype(&::IQS_ProfileDeInit) Defaults = nullptr;
    decltype(&::Device_GetDecimateFactorList) Factors = nullptr;
    decltype(&::IQS_Configuration) Configure = nullptr;
    decltype(&::IQS_BusTriggerStart) Start = nullptr;
    decltype(&::IQS_BusTriggerStop) Stop = nullptr;
    decltype(&::IQS_GetIQStream_PM1) Read = nullptr;

    std::mutex mutex;
    std::mutex devicesMutex;
    std::vector<DeviceInfo> listed;
    std::map<std::string, DeviceInfo> ethernetDevices;
    std::set<std::string> activeEndpoints;
    unsigned active = 0;
    bool ok = false;

    HarogicApi() {
#ifdef _WIN32
        if (!lib.open({"htra_api.dll"})) return;
#else
        if (!lib.open({"libhtraapi.so.0", "libhtraapi.so"})) return;
#endif

        ok = lib.get(Open, "Device_Open") &&
             lib.get(Close, "Device_Close") &&
             lib.get(Defaults, "IQS_ProfileDeInit") &&
             lib.get(Factors, "Device_GetDecimateFactorList") &&
             lib.get(Configure, "IQS_Configuration") &&
             lib.get(Start, "IQS_BusTriggerStart") &&
             lib.get(Stop, "IQS_BusTriggerStop") &&
             lib.get(Read, "IQS_GetIQStream_PM1");
    }
};

HarogicApi& harogicApi() {
    static HarogicApi api;
    return api;
}

bool openAccepted(int ret) {
    return ret == APIRETVAL_NoError || ret == -49;
}

std::string uidText(uint64_t uid) {
    char text[32];
    snprintf(text, sizeof(text), "%016llX",
             static_cast<unsigned long long>(uid));
    return text;
}

bool isEthernetConnection(const std::string& args) {
    return args == "eth" || args.rfind("eth:", 0) == 0;
}

bool makeBootProfile(const TuneSettings& s,
                     bool ethernet,
                     BootProfile_TypeDef& boot,
                     std::string& err,
                     const std::string& connection = {}) {
    boot = {};

    if (!ethernet) {
        boot.PhysicalInterface = PhysicalInterface_TypeDef::USB;
        boot.DevicePowerSupply =DevicePowerSupply_TypeDef::USBPortAndPowerPort;
        return true;
    }

    std::string address =
        radioOption(s, "harogic.ip", "192.168.1.100");
    double port = radioNumber(s, "harogic.port", 5000);

    // A registered source keeps its endpoint through retunes and reconnects.
    if (connection.rfind("eth:", 0) == 0) {
        const size_t separator = connection.rfind(':');
        if (separator <= 4 || separator + 1 == connection.size()) {
            err = "HAROGIC: invalid Ethernet connection";
            return false;
        }
        address = connection.substr(4, separator - 4);
        const std::string text = connection.substr(separator + 1);
        char* end = nullptr;
        port = std::strtod(text.c_str(), &end);
        if (end == text.c_str() || *end != '\0') {
            err = "HAROGIC: invalid Ethernet port";
            return false;
        }
    }

    unsigned int ip[4] = {};
    char extra = 0;

    const int count = sscanf(address.c_str(),
                             "%3u.%3u.%3u.%3u%c",
                             &ip[0], &ip[1], &ip[2], &ip[3], &extra);

    if (address.find_first_not_of("0123456789.") != std::string::npos ||
        count != 4 ||
        ip[0] > 255 || ip[1] > 255 ||
        ip[2] > 255 || ip[3] > 255 ||
        !std::isfinite(port) ||
        port < 1 || port > 65535 ||
        port != std::floor(port)) {
        err = "HAROGIC: invalid IPv4 address or port";
        return false;
    }

    boot.PhysicalInterface = PhysicalInterface_TypeDef::ETH;
    boot.DevicePowerSupply = DevicePowerSupply_TypeDef::USBPortAndPowerPort;
    boot.ETH_IPVersion = IPVersion_TypeDef::IPv4;

    for (int i = 0; i < 4; ++i)
        boot.ETH_IPAddress[i] = static_cast<uint8_t>(ip[i]);

    boot.ETH_RemotePort = static_cast<uint16_t>(port);
    boot.ETH_ReadTimeOut = 5000;
    return true;
}

// The caller holds the API mutex.
bool readDefaults(void** device,
                  IQS_Profile_TypeDef& profile,
                  std::vector<uint32_t>& factors,
                  std::string& err) {
    auto& api = harogicApi();

    int ret = api.Defaults(device, &profile);
    if (ret != APIRETVAL_NoError) {
        err = "IQS_ProfileDeInit returned " + std::to_string(ret);
        return false;
    }

    if (!std::isfinite(profile.NativeIQSampleRate_SPS) ||
        profile.NativeIQSampleRate_SPS <= 0) {
        err = "Invalid native IQ sample rate";
        return false;
    }

    factors.resize(65536);
    uint32_t count = 0;

    ret = api.Factors(device, factors.data(),
                      static_cast<uint32_t>(factors.size()), &count);

    if (ret != APIRETVAL_NoError ||
        count == 0 || count > factors.size()) {
        err = "Device_GetDecimateFactorList returned " +
              std::to_string(ret) + ", count=" + std::to_string(count);
        return false;
    }

    factors.resize(count);
    factors.erase(std::remove(factors.begin(), factors.end(), 0),
                  factors.end());
    std::sort(factors.begin(), factors.end());
    factors.erase(std::unique(factors.begin(), factors.end()),
                  factors.end());

    if (factors.empty()) {
        err = "No valid decimation factors";
        return false;
    }

    return true;
}

class HarogicSource : public NativeSource {
public:
    explicit HarogicSource(const DeviceInfo& d)
        : index_(isEthernetConnection(d.nativeArgs) ? 0 : std::stoi(d.nativeArgs)),
          serial_(d.serial),
          ethernet_(isEthernetConnection(d.nativeArgs)),
          connection_(d.nativeArgs) {}

    ~HarogicSource() override {
        stop();
    }

protected:
    bool openDevice(const TuneSettings& s,
                    std::string& err) override {
        auto& api = harogicApi();

        if (!api.ok) {
            err = "HAROGIC: HTRA API is unavailable";
            openFailure_ = OpenFailure::Final;
            return false;
        }

        if (ethernet_ && connection_ == "eth") {
            err = "HAROGIC: click Connect and select the Ethernet device first";
            openFailure_ = OpenFailure::Final;
            return false;
        }

        {
            std::lock_guard<std::mutex> lock(api.mutex);

            BootProfile_TypeDef boot = {};
            if (!makeBootProfile(s, ethernet_, boot, err, connection_)) {
                openFailure_ = OpenFailure::Final;
                return false;
            }

            BootInfo_TypeDef info = {};
            void* device = nullptr;

            int ret = api.Open(&device, index_, &boot, &info);

            if (!openAccepted(ret) || !device) {
                err = "HAROGIC: Device_Open returned " +
                      std::to_string(ret);
                // A failed open may leave a non-null, invalid handle.
                return false;
            }

            device_ = device;
            ++api.active;
            if (ethernet_) api.activeEndpoints.insert(connection_);

            if (!serial_.empty() &&
                uidText(info.DeviceInfo.DeviceUID) != serial_) {
                err = "HAROGIC: device order changed; refresh the device list";
                openFailure_ = OpenFailure::Final;
                return false;
            }

            fprintf(stderr,
                    "HAROGIC: %s opened, UID %s\n",
                    ethernet_ ? "ETH" : "USB",
                    uidText(info.DeviceInfo.DeviceUID).c_str());
            fflush(stderr);

            if (ret == -49)
                fprintf(stderr,
                        "HAROGIC: firmware/API version mismatch, continuing\n");

            if (!readDefaults(&device_, defaults_, factors_, err))
                return false;
        }

        return configure(s, err, false);
    }

    bool configure(const TuneSettings& s,
                   std::string& err, bool) override {
        auto& api = harogicApi();
        std::lock_guard<std::mutex> lock(api.mutex);

        if (!device_) {
            err = "HAROGIC: device is not open";
            return false;
        }

        const double nativeRate = defaults_.NativeIQSampleRate_SPS;
        const double want = s.sampleRate > 0 ? s.sampleRate : 4e6;

        uint32_t factor = factors_.front();
        double selectedRate = nativeRate / factor;

        for (uint32_t f : factors_) {
            const double hz = nativeRate / f;
            if (hz >= want - 0.5 && hz < selectedRate) {
                factor = f;
                selectedRate = hz;
            }
        }

        IQS_Profile_TypeDef input = defaults_;
        input.CenterFreq_Hz = s.centerHz;
        input.RefLevel_dBm = radioNumber(s, "harogic.reflevel", -30);
        input.DecimateFactor = factor;
        input.RxPort = RxPort_TypeDef::ExternalPort;
        input.Atten = -1;
        input.EnableIFAGC = 0;
        input.BusTimeout_ms = 100;

        input.TriggerSource = IQS_TriggerSource_TypeDef::Bus;
        input.TriggerMode = TriggerMode_TypeDef::Adaptive;
        input.EnableReTrigger = 0;

        const double formatSwitchRate = ethernet_ ? 20e6 : 64e6;

        input.DataFormat = selectedRate > formatSwitchRate
            ? DataFormat_TypeDef::Complex8bit
            : DataFormat_TypeDef::Complex16bit;

        profile_ = {};
        info_ = {};

        int ret = api.Configure(&device_, &input, &profile_, &info_);
        if (ret != APIRETVAL_NoError) {
            err = "HAROGIC: IQS_Configuration returned " +
                  std::to_string(ret);
            return false;
        }

        if (profile_.DataFormat != DataFormat_TypeDef::Complex8bit &&
            profile_.DataFormat != DataFormat_TypeDef::Complex16bit) {
            err = "HAROGIC: unsupported returned IQ format";
            return false;
        }

        const uint64_t bytesPerSample =
            profile_.DataFormat == DataFormat_TypeDef::Complex8bit ? 2 : 4;

        if (!std::isfinite(info_.IQSampleRate) ||
            info_.IQSampleRate <= 0 ||
            info_.PacketSamples == 0 ||
            info_.PacketDataSize <
                uint64_t(info_.PacketSamples) * bytesPerSample) {
            err = "HAROGIC: invalid IQ stream information";
            return false;
        }

        rate_ = info_.IQSampleRate;
        requested_ = s.sampleRate;
        conv_.resize(info_.PacketSamples);
        checkRate(want, err);

        fprintf(stderr,
                "HAROGIC: IQS configured, frequency=%.6f MHz, "
                "requested=%.6f MSps, actual=%.6f MSps, "
                "packet=%u, reference=%.1f dBm\n",
                profile_.CenterFreq_Hz / 1e6,
                want / 1e6, rate_ / 1e6,
                static_cast<unsigned>(info_.PacketSamples),
                profile_.RefLevel_dBm);
        fflush(stderr);
        return true;
    }

    bool needsRestart(const TuneSettings&) const override {
        return true;
    }

    void closeDevice() override {
        auto& api = harogicApi();
        std::lock_guard<std::mutex> lock(api.mutex);

        if (!device_) return;

        int ret = api.Close(&device_);
        if (ret != APIRETVAL_NoError)
            fprintf(stderr,
                    "HAROGIC: Device_Close returned %d\n", ret);

        device_ = nullptr;

        if (ethernet_) api.activeEndpoints.erase(connection_);

        if (api.active) --api.active;
    }

    void streamLoop() override {
        auto& api = harogicApi();

        {
            std::lock_guard<std::mutex> lock(api.mutex);
            int ret = api.Start(&device_);
            if (ret != APIRETVAL_NoError) {
                fprintf(stderr,
                        "HAROGIC: IQS_BusTriggerStart returned %d\n", ret);
                return;
            }
        }

        bool first = true;
        int lastWarning = 0;
        auto lastData = std::chrono::steady_clock::now();

        while (run_) {
            IQStream_TypeDef iq = {};
            int ret;
            bool ready = false;

            {
                std::lock_guard<std::mutex> lock(api.mutex);
                ret = api.Read(&device_, &iq);

                const bool dataWarning =
                    ret <= APIRETVAL_WARNING_IFOverflow &&
                    ret >= APIRETVAL_WARNING_ADCConfigError;

                if ((ret == APIRETVAL_NoError || dataWarning) &&
                    iq.AlternIQStream) {
                    const size_t n = conv_.size();

                    if (profile_.DataFormat ==
                        DataFormat_TypeDef::Complex8bit) {
                        const auto* p =
                            static_cast<const int8_t*>(iq.AlternIQStream);
                        for (size_t i = 0; i < n; ++i)
                            conv_[i] = cf32(p[2 * i] / 128.0f,
                                            p[2 * i + 1] / 128.0f);
                    } else {
                        const auto* p =
                            static_cast<const int16_t*>(iq.AlternIQStream);
                        for (size_t i = 0; i < n; ++i)
                            conv_[i] = cf32(p[2 * i] / 32768.0f,
                                            p[2 * i + 1] / 32768.0f);
                    }

                    ready = true;
                }
            }

            if (!run_) break;

            if (ret == APIRETVAL_WARNING_DataNotReady ||
                ret == APIRETVAL_WARNING_BusTimeOut) {
                if (std::chrono::steady_clock::now() - lastData >
                    std::chrono::seconds(2)) {
                    fprintf(stderr,
                            "HAROGIC: no IQ data for 2 seconds, status=%d\n",
                            ret);
                    break;
                }

                std::this_thread::sleep_for(
                    std::chrono::microseconds(100));
                continue;
            }

            if (!ready) {
                fprintf(stderr,
                        "HAROGIC: IQ read failed or invalid packet, status=%d\n",
                        ret);
                break;
            }

            if (ret != APIRETVAL_NoError && ret != lastWarning) {
                fprintf(stderr,
                        "HAROGIC: IQ data warning %d\n", ret);
                lastWarning = ret;
            }

            push(conv_.data(), conv_.size());
            lastData = std::chrono::steady_clock::now();

            if (first) {
                fprintf(stderr, "HAROGIC: first IQ packet received\n");
                fflush(stderr);
                first = false;
            }
        }

        std::lock_guard<std::mutex> lock(api.mutex);
        int ret = api.Stop(&device_);
        if (ret != APIRETVAL_NoError)
            fprintf(stderr,
                    "HAROGIC: IQS_BusTriggerStop returned %d\n", ret);
    }

private:
    int index_;
    std::string serial_;
    bool ethernet_ = false;
    std::string connection_;
    void* device_ = nullptr;

    IQS_Profile_TypeDef defaults_ = {};
    IQS_Profile_TypeDef profile_ = {};
    IQS_StreamInfo_TypeDef info_ = {};
    std::vector<uint32_t> factors_;
};

} // namespace

void listHarogic(std::vector<DeviceInfo>& out) {
    auto& api = harogicApi();
    if (!api.ok) return;

    // A slow network probe must not make a UI rescan wait for its timeout.
    std::unique_lock<std::mutex> lock(api.mutex, std::try_to_lock);

    if (!lock.owns_lock() || api.active) {
        std::lock_guard<std::mutex> devicesLock(api.devicesMutex);
        out.insert(out.end(), api.listed.begin(), api.listed.end());
        for (const auto& entry : api.ethernetDevices)
            out.push_back(entry.second);
        return;
    }

    std::vector<DeviceInfo> listed;

    BootProfile_TypeDef boot = {};
    boot.PhysicalInterface = PhysicalInterface_TypeDef::USB;
    boot.DevicePowerSupply =
        DevicePowerSupply_TypeDef::USBPortAndPowerPort;

    for (int index = 0; index < MAX_DEVICE; ++index) {
        void* device = nullptr;
        BootInfo_TypeDef info = {};

        int ret = api.Open(&device, index, &boot, &info);
        if (!openAccepted(ret) || !device) {
            if (index == 0 || ret != APIRETVAL_ERROR_BusOpenFailed)
                fprintf(stderr,
                        "HAROGIC: Device_Open(%d) returned %d\n",
                        index, ret);
            break;
        }

        DeviceInfo d;
        d.kind = DeviceInfo::Native;
        d.board = "harogic";
        d.serial = uidText(info.DeviceInfo.DeviceUID);
        d.nativeArgs = std::to_string(index);
        d.name = "HAROGIC USB " + d.serial;
        d.canTransmit = false;
        d.gainNote = "Use Reference level (dBm) in Radio settings.";

        if (ret == -49)
            fprintf(stderr,
                    "HAROGIC: firmware/API version mismatch, "
                    "continuing with %s\n", d.serial.c_str());

        IQS_Profile_TypeDef defaults = {};
        std::vector<uint32_t> factors;
        std::string err;

        if (readDefaults(&device, defaults, factors, err)) {
            const double nativeRate = defaults.NativeIQSampleRate_SPS;
            d.minRateHz = nativeRate / factors.back();
            d.maxRateHz = nativeRate / factors.front();

            for (uint32_t factor : factors) {
                const double hz = nativeRate / factor;
                d.rateRanges.emplace_back(hz, hz);
            }
            std::sort(d.rateRanges.begin(), d.rateRanges.end());
        } else {
            fprintf(stderr, "HAROGIC: %s\n", err.c_str());
        }

        RadioSetting reference;
        reference.type = RadioSetting::Number;
        reference.key = "harogic.reflevel";
        reference.label = "Reference level";
        reference.help = "Receiver reference level in dBm.";
        reference.minV = -100;
        reference.maxV = 7;
        reference.step = 1;
        reference.unit = "dBm";
        reference.def = "-30";
        d.settings.push_back(reference);

        ret = api.Close(&device);
        if (ret != APIRETVAL_NoError) {
            fprintf(stderr,
                    "HAROGIC: Device_Close returned %d\n", ret);
            break;
        }

        listed.push_back(d);
        fprintf(stderr, "HAROGIC: USB device %d, UID %s\n",
                index, d.serial.c_str());
    }

    DeviceInfo ethernet;
    ethernet.kind = DeviceInfo::Native;
    ethernet.board = "harogic";
    ethernet.nativeArgs = "eth";
    ethernet.name = "HAROGIC ETH";
    ethernet.network = true;
    ethernet.canTransmit = false;
    ethernet.gainNote = "Use Reference level (dBm) in Radio settings.";

    RadioSetting reference;
    reference.type = RadioSetting::Number;
    reference.key = "harogic.reflevel";
    reference.label = "Reference level";
    reference.help = "Receiver reference level in dBm.";
    reference.minV = -100;
    reference.maxV = 7;
    reference.step = 1;
    reference.unit = "dBm";
    reference.def = "-30";
    ethernet.settings.push_back(reference);

    listed.push_back(ethernet);

    std::lock_guard<std::mutex> devicesLock(api.devicesMutex);
    api.listed = std::move(listed);
    out.insert(out.end(), api.listed.begin(), api.listed.end());
    for (const auto& entry : api.ethernetDevices)
        out.push_back(entry.second);
    fflush(stderr);
}

std::unique_ptr<IqSource> makeHarogic(const DeviceInfo& d) {
    return std::make_unique<HarogicSource>(d);
}

HarogicConnectResult harogicConnectEthernet(const TuneSettings& settings) {
    HarogicConnectResult result;
    auto& api = harogicApi();
    if (!api.ok) {
        result.error = "HAROGIC: HTRA API is unavailable";
        return result;
    }

    BootProfile_TypeDef boot = {};
    if (!makeBootProfile(settings, true, boot, result.error)) return result;

    const std::string endpoint =
        std::to_string(boot.ETH_IPAddress[0]) + "." +
        std::to_string(boot.ETH_IPAddress[1]) + "." +
        std::to_string(boot.ETH_IPAddress[2]) + "." +
        std::to_string(boot.ETH_IPAddress[3]) + ":" +
        std::to_string(boot.ETH_RemotePort);
    const std::string connection = "eth:" + endpoint;

    std::lock_guard<std::mutex> lock(api.mutex);
    {
        std::lock_guard<std::mutex> devicesLock(api.devicesMutex);
        const auto it = api.ethernetDevices.find(connection);
        if (it != api.ethernetDevices.end()) {
            const int held = deviceHolder(it->second);
            if (held) {
                result.error = "HAROGIC: " + endpoint + " is in use by " +
                    deviceHolderText(held) + "; select its existing Source entry";
                return result;
            }
        }
    }
    if (api.activeEndpoints.count(connection)) {
        result.error = "HAROGIC: " + endpoint +
            " is in use; select its existing Source entry";
        return result;
    }

    BootInfo_TypeDef info = {};
    void* device = nullptr;
    int ret = api.Open(&device, 0, &boot, &info);
    if (!openAccepted(ret) || !device) {
        // A failed open may leave a non-null, invalid handle. Do not close it.
        result.error = "HAROGIC: Device_Open(" + endpoint + ") returned " +
            std::to_string(ret);
        return result;
    }

    const auto close = [&api, &device](void*) { api.Close(&device); };
    std::unique_ptr<void, decltype(close)> guard(device, close);
    if (ret == -49)
        fprintf(stderr, "HAROGIC: firmware/API version mismatch, continuing\n");

    IQS_Profile_TypeDef defaults = {};
    std::vector<uint32_t> factors;
    if (!readDefaults(&device, defaults, factors, result.error)) return result;

    ret = api.Close(&device);
    (void)guard.release();
    if (ret != APIRETVAL_NoError) {
        result.error = "HAROGIC: Device_Close returned " + std::to_string(ret);
        return result;
    }

    DeviceInfo d;
    d.kind = DeviceInfo::Native;
    d.board = "harogic";
    d.serial = uidText(info.DeviceInfo.DeviceUID);
    d.nativeArgs = connection;
    d.name = "HAROGIC ETH " + endpoint;
    d.network = true;
    d.canTransmit = false;
    d.gainNote = "Use Reference level (dBm) in Radio settings.";
    const double nativeRate = defaults.NativeIQSampleRate_SPS;
    d.minRateHz = nativeRate / factors.back();
    d.maxRateHz = nativeRate / factors.front();
    for (uint32_t factor : factors) {
        const double hz = nativeRate / factor;
        d.rateRanges.emplace_back(hz, hz);
    }
    std::sort(d.rateRanges.begin(), d.rateRanges.end());

    RadioSetting reference;
    reference.type = RadioSetting::Number;
    reference.key = "harogic.reflevel";
    reference.label = "Reference level";
    reference.help = "Receiver reference level in dBm.";
    reference.minV = -100;
    reference.maxV = 7;
    reference.step = 1;
    reference.unit = "dBm";
    reference.def = "-30";
    d.settings.push_back(reference);

    {
        std::lock_guard<std::mutex> devicesLock(api.devicesMutex);
        api.ethernetDevices[connection] = d;
    }
    result.device = std::move(d);
    result.ok = true;
    fprintf(stderr, "HAROGIC: registered ETH %s, UID %s\n",
            endpoint.c_str(), result.device.serial.c_str());
    fflush(stderr);
    return result;
}

std::vector<DeviceInfo> harogicEthernetDevices() {
    auto& api = harogicApi();
    std::lock_guard<std::mutex> lock(api.devicesMutex);
    std::vector<DeviceInfo> result;
    for (const auto& entry : api.ethernetDevices)
        result.push_back(entry.second);
    return result;
}

} // namespace native
} // namespace dect2
