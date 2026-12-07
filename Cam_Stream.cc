#include <opencv2/opencv.hpp>
#include "Sensor_Manager.hpp"

#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include <chrono>

namespace {

constexpr int CAM_INDEX = 0;
constexpr int PORT = 8080;
constexpr int DEFAULT_WIDTH = 640;
constexpr int DEFAULT_HEIGHT = 480;

// GitHub 원본의 스트리밍 설정 유지
constexpr int JPEG_QUALITY = 75;
constexpr int FRAME_INTERVAL_MS = 33;
constexpr int LISTEN_BACKLOG = 16;
constexpr std::size_t REQ_BUF_SIZE = 2048;

const char* SIGNAL_FILE = "/tmp/cam_signal";

int g_frame_width = DEFAULT_WIDTH;
int g_frame_height = DEFAULT_HEIGHT;
SensorManager* g_sensor_manager = nullptr;

volatile std::sig_atomic_t g_running = 1;
std::mutex g_camera_mutex;

void HandleSignal(int) {
    g_running = 0;
}

int read_signal() {
    std::ifstream f(SIGNAL_FILE);
    int val = 0;
    if (f >> val) {
        return val == 1 ? 1 : 0;
    }
    return 0;
}

bool ensure_signal_file() {
    std::ifstream existing(SIGNAL_FILE);
    if (existing.good()) {
        return true; // 기존 외부 프로그램의 신호 값을 덮어쓰지 않음
    }

    std::ofstream created(SIGNAL_FILE);
    if (!created) {
        std::cerr << "신호 파일 생성 실패: " << SIGNAL_FILE << '\n';
        return false;
    }
    created << "0";
    return static_cast<bool>(created);
}

std::string read_html() {
    std::ifstream f("index.html");
    if (!f) {
        return "<!doctype html><html lang='ko'><meta charset='utf-8'>"
               "<title>Error</title><body>index.html을 찾을 수 없습니다.</body></html>";
    }
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

bool send_all(int sock, const char* data, std::size_t length) {
    std::size_t sent = 0;
    while (sent < length) {
        const ssize_t n = send(sock, data + sent, length - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        sent += static_cast<std::size_t>(n);
    }
    return true;
}

bool send_text(int sock, const std::string& data) {
    return send_all(sock, data.data(), data.size());
}

void send_response(int sock, const std::string& status,
                   const std::string& content_type,
                   const std::string& body) {
    std::ostringstream response;
    response << "HTTP/1.1 " << status << "\r\n"
             << "Content-Type: " << content_type << "\r\n"
             << "Content-Length: " << body.size() << "\r\n"
             << "Connection: close\r\n\r\n"
             << body;
    send_text(sock, response.str());
}

void handle_client(int client_sock) {
    char buf[REQ_BUF_SIZE] = {};
    const ssize_t received = read(client_sock, buf, sizeof(buf) - 1);

    if (received <= 0) {
        close(client_sock);
        return;
    }

    const std::string req(buf, static_cast<std::size_t>(received));

    if (req.rfind("POST /stop", 0) == 0) {
        std::ofstream f(SIGNAL_FILE);
        if (!f) {
            send_response(client_sock, "500 Internal Server Error",
                          "text/plain; charset=utf-8", "signal file error");
        } else {
            f << "0";
            f.close();
            send_response(client_sock, "200 OK", "text/plain; charset=utf-8", "0");
        }
    }
    else if (req.rfind("GET /sensor", 0) == 0) {
        if (g_sensor_manager == nullptr) {
            send_response(client_sock, "503 Service Unavailable",
                          "application/json", "{\"error\":\"sensor unavailable\"}");
        } else {
            const SensorData data = g_sensor_manager->GetLatest();
            std::ostringstream body;
            body << "{\"distance_cm\":";
            if (data.distance_valid) body << data.distance_cm;
            else body << "null";

            body << ",\"distance_valid\":"
                 << (data.distance_valid ? "true" : "false")
                 << ",\"warning\":"
                 << (data.warning ? "true" : "false") << "}";

            send_response(client_sock, "200 OK", "application/json",
                          body.str());
        }
    }
    else if (req.rfind("GET /status", 0) == 0) {
        send_response(client_sock, "200 OK", "text/plain",
                      std::to_string(read_signal()));
    }
    else if (req.rfind("GET /stream", 0) == 0) {
        if (read_signal() != 1) {
            send_response(client_sock, "503 Service Unavailable",
                          "text/plain", "stream is stopped");
            close(client_sock);
            return;
        }

        // OpenCV VideoCapture는 단일 카메라 장치를 공유하므로 한 스트림만 허용
        std::lock_guard<std::mutex> camera_lock(g_camera_mutex);

        cv::VideoCapture cap(CAM_INDEX, cv::CAP_V4L2);
        if (!cap.isOpened()) {
            send_response(client_sock, "503 Service Unavailable",
                          "text/plain", "camera open failed");
            close(client_sock);
            return;
        }

        cap.set(cv::CAP_PROP_FRAME_WIDTH, g_frame_width);
        cap.set(cv::CAP_PROP_FRAME_HEIGHT, g_frame_height);

        const std::string header =
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: multipart/x-mixed-replace; boundary=frame\r\n"
            "Cache-Control: no-cache\r\n"
            "Connection: close\r\n\r\n";

        if (!send_text(client_sock, header)) {
            cap.release();
            close(client_sock);
            return;
        }

        cv::Mat frame;
        std::vector<uchar> jpg;

        while (g_running && read_signal() == 1) {
            if (!cap.read(frame) || frame.empty()) break;

            if (!cv::imencode(".jpg", frame, jpg,
                              {cv::IMWRITE_JPEG_QUALITY, JPEG_QUALITY})) {
                continue;
            }

            std::ostringstream part;
            part << "--frame\r\n"
                 << "Content-Type: image/jpeg\r\n"
                 << "Content-Length: " << jpg.size() << "\r\n\r\n";

            if (!send_text(client_sock, part.str()) ||
                !send_all(client_sock,
                          reinterpret_cast<const char*>(jpg.data()), jpg.size()) ||
                !send_text(client_sock, "\r\n")) {
                break;
            }

            std::this_thread::sleep_for(
                std::chrono::milliseconds(FRAME_INTERVAL_MS));
        }

        cap.release();
    }
    else {
        const std::string html = read_html();
        send_response(client_sock, "200 OK", "text/html; charset=utf-8", html);
    }

    close(client_sock);
}

} // namespace

int main(int argc, char* argv[]) {
    std::signal(SIGPIPE, SIG_IGN);
    std::signal(SIGINT, HandleSignal);
    std::signal(SIGTERM, HandleSignal);

    // 실행 인자: ./cam_server [가로] [세로]
    if (argc == 3) {
        const int w = std::atoi(argv[1]);
        const int h = std::atoi(argv[2]);
        if (w <= 0 || h <= 0) {
            std::cerr << "사용법: " << argv[0]
                      << " [가로] [세로] (예: 1280 720)\n";
            return 1;
        }
        g_frame_width = w;
        g_frame_height = h;
    } else if (argc != 1) {
        std::cerr << "사용법: " << argv[0] << " [가로] [세로]\n";
        return 1;
    }

    if (!ensure_signal_file()) return 1;

    SensorManager sensor;
    if (!sensor.Start()) {
        std::cerr << "센서 초기화 실패\n";
        return 1;
    }
    g_sensor_manager = &sensor;

    const int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) {
        std::cerr << "socket 생성 실패: " << std::strerror(errno) << '\n';
        sensor.Stop();
        return 1;
    }

    int opt = 1;
    if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0) {
        std::cerr << "setsockopt 실패: " << std::strerror(errno) << '\n';
        close(server_fd);
        sensor.Stop();
        return 1;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(PORT);

    if (bind(server_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        std::cerr << "bind 실패 (포트 " << PORT << "): "
                  << std::strerror(errno) << '\n';
        close(server_fd);
        sensor.Stop();
        return 1;
    }

    if (listen(server_fd, LISTEN_BACKLOG) < 0) {
        std::cerr << "listen 실패: " << std::strerror(errno) << '\n';
        close(server_fd);
        sensor.Stop();
        return 1;
    }

    std::cout << "서버 시작 (포트: " << PORT << ", 해상도: "
              << g_frame_width << "x" << g_frame_height << ")\n";

    while (g_running) {
        const int client_sock = accept(server_fd, nullptr, nullptr);
        if (client_sock < 0) {
            if (errno == EINTR) continue;
            if (g_running) {
                std::cerr << "accept 실패: " << std::strerror(errno) << '\n';
            }
            break;
        }

        try {
            std::thread(handle_client, client_sock).detach();
        } catch (const std::exception& e) {
            std::cerr << "클라이언트 스레드 생성 실패: " << e.what() << '\n';
            close(client_sock);
        }
    }

    close(server_fd);
    sensor.Stop();
    g_sensor_manager = nullptr;
    std::cout << "서버 종료\n";
    return 0;
}
