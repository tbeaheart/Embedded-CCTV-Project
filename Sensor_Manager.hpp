#ifndef SENSOR_MANAGER_HPP
#define SENSOR_MANAGER_HPP

#include <atomic>
#include <future>
#include <mutex>
#include <thread>

struct SensorData {
    float distance_cm = 0.0f;
    bool distance_valid = false;
    bool warning = false;
};

class SensorManager {
public:
    SensorManager();
    ~SensorManager();

    SensorManager(const SensorManager&) = delete;
    SensorManager& operator=(const SensorManager&) = delete;

    bool Start();
    void Stop();

    SensorData GetLatest() const;

private:
    void WorkerLoop(std::promise<bool> initResult);

    std::atomic<bool> stop_requested_;
    mutable std::mutex data_mutex_;
    SensorData latest_data_;
    std::thread worker_;
};

#endif
