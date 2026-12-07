#include "Sensor_Manager.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <thread>

namespace {
volatile std::sig_atomic_t g_stop_requested = 0;

void HandleSignal(int signalNumber) {
    (void)signalNumber;
    g_stop_requested = 1;
}
}

int main() {
    std::signal(SIGINT, HandleSignal);
    std::signal(SIGTERM, HandleSignal);

    SensorManager sensor;

    std::printf("센서 초기화 중...\n");

    if (!sensor.Start()) {
        std::fprintf(stderr, "센서 초기화 실패\n");
        return 1;
    }

    std::printf("센서 초기화 성공. 측정을 시작합니다.\n");
    std::printf("종료하려면 Ctrl+C를 누르세요.\n");

    while (!g_stop_requested) {
        const SensorData data = sensor.GetLatest();

        if (data.distance_valid) {
            std::printf(
                "거리: %.2f cm | 경고: %s\n",
                data.distance_cm,
                data.warning ? "ON" : "OFF"
            );
        }
        else {
            std::printf("거리 측정 실패\n");
        }

        std::this_thread::sleep_for(
            std::chrono::milliseconds(1000)
        );
    }

    std::printf("센서 종료 중...\n");
    sensor.Stop();

    std::printf("센서 테스트 종료\n");

    return 0;
}
