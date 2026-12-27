#include "sensors.h"
#if __has_include(<FvSDK.h>)
#include <FvSDK.h>
#define FRAMEVIEW 1
#endif

// The public SDK of NVIDIA FrameView lies on every computer with the NVIDIA App. Without it Frame is built without this part.

struct FrameView::Shared {
    std::mutex lock;
    std::condition_variable news;
    bool figures = false, frames = false;     // what is asked for
    bool stop = false, ended = false;
    bool working = false;                     // it starts or runs
    double cpuTemperature = 0, cpuPower = 0, gpuVoltage = 0;
    Ticks told[3] = {};                       // when they were read
    FrameCounter* counter = nullptr;          // null once nobody listens any more
};

FrameView::FrameView(FrameCounter& frames) : shared_(std::make_shared<Shared>()) { shared_->counter = &frames; }

FrameView::~FrameView() {
    std::unique_lock guard(shared_->lock);
    shared_->stop = true;
    shared_->counter = nullptr;
    shared_->news.notify_all();
    // Closing takes a moment only. A service that hangs must not keep the program from ending.
    if (shared_->working && !shared_->news.wait_for(guard, std::chrono::seconds(3), [&] { return shared_->ended; })) logLine("FrameView does not answer");
}

void FrameView::run(bool figures, bool frames) {
    std::lock_guard guard(shared_->lock);
    if (shared_->figures == figures && shared_->frames == frames) return;
    shared_->figures = figures;
    shared_->frames = frames;
    shared_->news.notify_all();
#ifdef FRAMEVIEW
    if (shared_->working || !(figures || frames) || !installed()) return;
    shared_->working = true;
    shared_->ended = false;
    std::thread([shared = shared_] { loop(shared); }).detach();
#endif
}

void FrameView::read(Readings& r) {
    std::lock_guard guard(shared_->lock);
    r.view = shared_->working && shared_->figures;
    auto recent = [&](int i, double value) { return shared_->told[i] > now() - 6 * kSecond ? value : 0; };
    r.cpuTemperature = recent(0, shared_->cpuTemperature);
    r.cpuPower = recent(1, shared_->cpuPower);
    r.gpuVoltage = recent(2, shared_->gpuVoltage);
}

#ifndef FRAMEVIEW

bool FrameView::installed() { return false; }
void FrameView::loop(std::shared_ptr<Shared>) {}

#else

bool FrameView::installed() {
    static const bool found = [] {
        SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT), service = manager ? OpenServiceW(manager, L"FvSvc", SERVICE_QUERY_STATUS) : nullptr;
        if (service) CloseServiceHandle(service);
        if (manager) CloseServiceHandle(manager);
        return service != nullptr;
    }();
    return found;
}

namespace {

// The latest value of a kind, if there is one.
template <class T> bool latest(FvSession session, FvMetricType type, T& value) {
    Samples ask;
    ask.type = type;
    FvSDK_ReadData(session, &ask, 1);
    if (!ask.mNumSamples) return false;
    std::vector<T> list(ask.mNumSamples);
    ask.mData = list.data();
    if (FvSDK_ReadData(session, &ask, 1) != FV_SUCCESS || !ask.mNumSamples) return false;
    value = list[std::min(ask.mNumSamples, list.size()) - 1];
    return true;
}

}  // namespace

void FrameView::loop(std::shared_ptr<Shared> shared) {
    SetThreadDescription(GetCurrentThread(), L"Frame NVIDIA FrameView");
    constexpr Ticks kLinger = 20 * kSecond;   // whoever hides the statistics may want them back soon
    FvSession session = nullptr;
    HANDLE pipe = nullptr;                    // belongs to the SDK
    int enabled = 0;                          // 1 figures, 2 frames
    Ticks idle = 0, sampleAt = 0, retryAt = 0;
    std::string text;
    auto close = [&] {
        if (!session) return;
        FvSDK_StopSession(session);
        FvSDK_DestroySession(session);
        FvSDK_Shutdown();
        session = nullptr;
        pipe = nullptr;
        enabled = 0;
        text.clear();
        logLine("FrameView closed");
    };
    std::unique_lock guard(shared->lock);
    while (!shared->stop) {
        const int wanted = int(shared->figures) | int(shared->frames) << 1;
        if (!wanted) {
            if (!idle) idle = now();
            const Ticks left = session ? idle + kLinger - now() : 0;
            if (left > 0) {
                shared->news.wait_for(guard, std::chrono::milliseconds(left / kMs + 1));
                continue;
            }
            if (!session) break;
            guard.unlock();
            close();
            guard.lock();
            continue;  // somebody may have changed their mind meanwhile
        }
        idle = 0;
        if (now() < retryAt) {
            shared->news.wait_for(guard, std::chrono::milliseconds((retryAt - now()) / kMs + 1));
            continue;
        }
        guard.unlock();

        // Everything that talks to the service happens without the lock.
        FvStatus error = FV_SUCCESS;
        if (!session) {
            const Ticks begin = now();
            error = FvSDK_Initialize();
            if (!error) error = FvSDK_CreateSession(&session);
            if (error || !session) logLine("FrameView does not start: %x", error), session = nullptr;
            else logLine("FrameView is open after %.0f ms", double(now() - begin) / kMs);
        }
        if (session && enabled != wanted) {
            std::vector<FvMetricType> list;
            if (wanted & 1) list.insert(list.end(), {eCPUPkgTemp, eCPUPwr, eGPUVoltage});
            if (wanted & 2) list.push_back(eFrame);
            error = FvSDK_EnableMetrics(session, list.data(), (unsigned)list.size());
            if (!enabled) FvSDK_StartSession(session);  // enabling may have done that
            if (!error && wanted & 2 && !pipe) error = FvSDK_GetPerFrameDataPipe(session, (void**)&pipe);
            if (error) logLine("FrameView refuses %d: %x", wanted, error);
            enabled = wanted;
        }
        double temperature = 0, power = 0, voltage = 0;
        if (session && !error && now() >= sampleAt) {
            sampleAt = now() + kSecond / 4;
            const FvStatus state = FvSDK_SampleData(session, FVSDK_SAMPLEDATA_DONOTWAIT);
            if (state == FV_INVALID_SESSION || state == FV_SERVICE_ERROR || state == FV_SDK_SESSION_NOT_STARTED) error = state, logLine("FrameView has stopped: %x", state);
            CPUPkgTemp t;
            CPUPwr p;
            GPUVoltage v;
            if (wanted & 1 && !error) {
                if (latest(session, eCPUPkgTemp, t)) temperature = t.mCPUPkgTemp;
                if (latest(session, eCPUPwr, p)) power = p.mPkgPwr;
                if (latest(session, eGPUVoltage, v)) voltage = v.mGPUVoltage;
            }
        }
        // A line for every frame: process, swap chain, moment, ms since the one before, and two more.
        std::vector<std::tuple<DWORD, uint64_t, Ticks, float>> frames;
        for (DWORD there = 0; pipe && !error && PeekNamedPipe(pipe, nullptr, 0, nullptr, &there, nullptr) && there;) {
            const size_t old = text.size();
            text.resize(old + there);
            DWORD got = 0;
            if (!ReadFile(pipe, text.data() + old, there, &got, nullptr)) got = 0;
            text.resize(old + got);
            if (!got) break;
        }
        size_t from = 0;
        for (size_t end; (end = text.find('\n', from)) != std::string::npos; from = end + 1) {
            char* at = text.data() + from;
            const DWORD process = strtoul(at, &at, 10);
            if (!process || *at++ != ',') continue;  // the first line has the names
            const uint64_t chain = strtoull(at, &at, 16);
            if (*at++ != ',') continue;
            const int64_t moment = strtoll(at, &at, 10);
            if (*at++ != ',') continue;
            frames.emplace_back(process, chain, fromQpc(moment), strtof(at, nullptr));
        }
        text.erase(0, from);
        if (error) {
            close();
            retryAt = now() + 15 * kSecond;
        }

        guard.lock();
        if (shared->counter) for (auto& [process, chain, time, ms] : frames) shared->counter->add(process, chain, FrameCounter::View, time, ms);
        auto keep = [&](int i, double& place, double value) { if (value > 0) place = value, shared->told[i] = now(); };
        keep(0, shared->cpuTemperature, temperature);
        keep(1, shared->cpuPower, power);
        keep(2, shared->gpuVoltage, voltage);
        if (shared->stop) break;
        shared->news.wait_for(guard, std::chrono::milliseconds(pipe ? 50 : 250));
    }
    guard.unlock();
    close();
    guard.lock();
    shared->working = false;
    shared->ended = true;
    std::fill(shared->told, shared->told + 3, 0);
    shared->news.notify_all();
}

#endif
