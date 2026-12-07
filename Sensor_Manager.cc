
#include "Sensor_Manager.hpp"
#include "gpio.hpp"

#include <lgpio.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <thread>
#include <utility>

namespace {

constexpr int kChipDevice = 0;
constexpr int kTrigPin = 23;
constexpr int kEchoPin = 24;
constexpr unsigned int kBuzzerPin = 18;

// 감지 시작 및 해제 거리
constexpr float kStartCm = 10.0f;
constexpr float kStopCm = 15.0f;

constexpr long kStartTimeoutUs = 60000;
constexpr long kEchoTimeoutUs = 30000;

constexpr float kSpeedCmPerUs = 0.0343f;
constexpr int kIntervalMs = 500;

constexpr const char* kSignalFile = "/tmp/cam_signal";
constexpr const char* kTempSignalFile = "/tmp/cam_signal.tmp";

// 상태 파일을 임시 파일에 기록한 뒤 교체
bool WriteSignal(int value) {
    {
        std::ofstream file(kTempSignalFile);
        if (!file.is_open()) {
            return false;
        }

        file << value;
        file.close();

        if (!file) {
            return false;
        }
    }

    return std::rename(kTempSignalFile, kSignalFile) == 0;
}

long WaitFor(int handle, int gpio, int level, long timeoutUs) {
    const std::uint64_t start = lguTimestamp();

    for (;;) {
        const int value = lgGpioRead(handle, gpio);

        if (value < 0) {
            return -1;
        }

        const long elapsed =
            static_cast<long>((lguTimestamp() - start) / 1000);

        if (value == level) {
            return elapsed;
        }

        if (elapsed > timeoutUs) {
            return -1;
        }
    }
}

long MeasureEchoUs(int handle) {
    if (lgGpioRead(handle, kEchoPin) != 0) {
        return -1;
    }

    if (lgGpioWrite(handle, kTrigPin, 1) != LG_OKAY) {
        return -1;
    }

    lguSleep(0.00001);

    if (lgGpioWrite(handle, kTrigPin, 0) != LG_OKAY) {
        return -1;
    }

    if (WaitFor(handle, kEchoPin, 1, kStartTimeoutUs) < 0) {
        return -1;
    }

    return WaitFor(handle, kEchoPin, 0, kEchoTimeoutUs);
}

float ToCm(long echoUs) {
    return (static_cast<float>(echoUs) * kSpeedCmPerUs) / 2.0f;
}

} // namespace

SensorManager::SensorManager()
    : stop_requested_(true) {
}

SensorManager::~SensorManager() {
    Stop();
}

bool SensorManager::Start() {
    if (worker_.joinable()) {
        return false;
    }

    stop_requested_.store(false);

    std::promise<bool> initResult;
    std::future<bool> initFuture = initResult.get_future();

    try {
        worker_ = std::thread(
            &SensorManager::WorkerLoop,
            this,
            std::move(initResult)
        );
    }
    catch (...) {
        stop_requested_.store(true);
        return false;
    }

    const bool initialized = initFuture.get();

    if (!initialized && worker_.joinable()) {
        worker_.join();
    }

    return initialized;
}

void SensorManager::Stop() {
    stop_requested_.store(true);

    if (worker_.joinable()) {
        worker_.join();
    }

    WriteSignal(0);
}

SensorData SensorManager::GetLatest() const {
    std::lock_guard<std::mutex> lock(data_mutex_);
    return latest_data_;
}

void SensorManager::WorkerLoop(std::promise<bool> initResult) {

    // 프로그램 시작 시 카메라 대기 상태
    if (!WriteSignal(0)) {
        std::fprintf(stderr, "카메라 상태 파일 초기화 실패\n");
    }

    const int handle = lgGpiochipOpen(kChipDevice);

    if (handle < 0) {
        std::fprintf(stderr, "LGPIO 칩 열기 실패\n");
        initResult.set_value(false);
        return;
    }

    Gpio buzzer(kBuzzerPin, Gpio::kOutputLow);

    if (!buzzer.ok()) {
        std::fprintf(stderr, "버저 GPIO 초기화 실패\n");
        lgGpiochipClose(handle);
        initResult.set_value(false);
        return;
    }

    if (lgGpioClaimOutput(handle, 0, kTrigPin, 0) != LG_OKAY) {
        std::fprintf(stderr, "TRIG GPIO 설정 실패\n");
        buzzer.Set(0);
        lgGpiochipClose(handle);
        initResult.set_value(false);
        return;
    }

    if (lgGpioClaimInput(handle, 0, kEchoPin) != LG_OKAY) {
        std::fprintf(stderr, "ECHO GPIO 설정 실패\n");
        lgGpioFree(handle, kTrigPin);
        buzzer.Set(0);
        lgGpiochipClose(handle);
        initResult.set_value(false);
        return;
    }

    initResult.set_value(true);

    std::printf("센서 측정 시작\n");

    // 카메라 작동 상태
    bool camera_active = false;

    while (!stop_requested_.load()) {

        const long echoUs = MeasureEchoUs(handle);

        SensorData data;

        if (echoUs >= 0) {
            data.distance_cm = ToCm(echoUs);
            data.distance_valid = true;

            // 감지 시작: 10cm 이내
            if (data.distance_cm <= kStartCm) {
                camera_active = true;
            }
            // 감지 해제: 15cm 초과
            else if (data.distance_cm > kStopCm) {
                camera_active = false;
            }
        }

        // 센서 상태를 리눅스 상태 파일에 반영
        const int signal = camera_active ? 1 : 0;

        if (!WriteSignal(signal)) {
            std::fprintf(stderr, "카메라 상태 파일 기록 실패\n");
        }

        // 감지 상태에 맞춰 부저 제어
        data.warning = camera_active;

        if (!buzzer.Set(camera_active ? 1 : 0)) {
            std::fprintf(stderr, "버저 제어 실패\n");
            break;
        }

        {
            std::lock_guard<std::mutex> lock(data_mutex_);
            latest_data_ = data;
        }

        if (data.distance_valid) {
            std::printf(
                "거리: %.2f cm / Signal: %d / 경고: %s\n",
                data.distance_cm,
                signal,
                camera_active ? "ON" : "OFF"
            );
        }
        else {
            std::printf("거리 측정 실패 / 기존 상태 유지\n");
        }

        std::this_thread::sleep_for(
            std::chrono::milliseconds(kIntervalMs)
        );
    }

    // 종료 시 부저와 카메라 모두 끄기
    buzzer.Set(0);
    WriteSignal(0);

    lgGpioFree(handle, kEchoPin);
    lgGpioFree(handle, kTrigPin);
    lgGpiochipClose(handle);

    std::printf("센서 측정 종료\n");
}
