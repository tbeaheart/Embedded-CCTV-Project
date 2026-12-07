#include <opencv2/opencv.hpp>
#include "Sensor_Manager.hpp"

#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>

#include <fstream>
#include <sstream>
#include <thread>
#include <vector>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <chrono>
#include <string>
#include <chrono>

constexpr int CAM_INDEX = 0;
constexpr int PORT = 8080;
constexpr int DEFAULT_WIDTH = 640;
constexpr int DEFAULT_HEIGHT = 480;

const char* SIGNAL_FILE = "/tmp/cam_signal";

int g_frame_width = DEFAULT_WIDTH;
int g_frame_height = DEFAULT_HEIGHT;

SensorManager* g_sensor_manager = nullptr;

// 상태 파일 읽기
int read_signal() {
    std::ifstream file(SIGNAL_FILE);
    int value = 0;

    if (file >> value) {
        return value == 1 ? 1 : 0;
    }

    return 0;
}

// HTML 파일 읽기
std::string read_html() {
    std::ifstream file("index.html");
    std::stringstream stream;
    stream << file.rdbuf();
    return stream.str();
}

// HTTP 응답 전송
void send_response(int client_sock,
                   const std::string& content_type,
                   const std::string& body) {

    std::string response =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: " + content_type + "\r\n"
        "Content-Length: " + std::to_string(body.size()) +
        "\r\nConnection: close\r\n\r\n" + body;

    send(client_sock, response.c_str(), response.size(), MSG_NOSIGNAL);
}

// 클라이언트 요청 처리
void handle_client(int client_sock) {

    char buffer[1024] = {0};

    if (read(client_sock, buffer, sizeof(buffer) - 1) <= 0) {
        close(client_sock);
        return;
    }

    std::string request(buffer);

    // 센서 데이터 API
    if (request.find("GET /sensor") == 0) {

        SensorData data = g_sensor_manager->GetLatest();

        std::ostringstream body;
        body << "{\"distance_cm\":";

        if (data.distance_valid) {
            body << data.distance_cm;
        } else {
            body << "null";
        }

        body << ",\"distance_valid\":"
             << (data.distance_valid ? "true" : "false")
             << ",\"warning\":"
             << (data.warning ? "true" : "false")
             << "}";

        send_response(
            client_sock,
            "application/json",
            body.str()
        );
    }

    // 카메라 상태 API
    else if (request.find("GET /status") == 0) {

        send_response(
            client_sock,
            "text/plain",
            std::to_string(read_signal())
        );
    }

    // 카메라 영상 스트림
    else if (request.find("GET /stream") == 0) {

        // 상태값이 1일 때만 카메라 시작
        if (read_signal() != 1) {
            std::string response =
                "HTTP/1.1 503 Service Unavailable\r\n"
                "Connection: close\r\n\r\n";

            send(
                client_sock,
                response.c_str(),
                response.size(),
                MSG_NOSIGNAL
            );

            close(client_sock);
            return;
        }

        cv::VideoCapture camera(CAM_INDEX, cv::CAP_V4L2);

        camera.set(cv::CAP_PROP_FRAME_WIDTH, g_frame_width);
        camera.set(cv::CAP_PROP_FRAME_HEIGHT, g_frame_height);

        if (!camera.isOpened()) {
            close(client_sock);
            return;
        }

        std::string header =
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: multipart/x-mixed-replace; boundary=frame\r\n\r\n";

        if (send(
            client_sock,
            header.c_str(),
            header.size(),
            MSG_NOSIGNAL
        ) <= 0) {
            camera.release();
            close(client_sock);
            return;
        }

        cv::Mat frame;
        std::vector<uchar> jpeg;

        // 상태값이 1인 동안에만 영상 송출
        while (read_signal() == 1) {

            if (!camera.read(frame) || frame.empty()) {
                break;
            }

            cv::imencode(
                ".jpg",
                frame,
                jpeg,
                {cv::IMWRITE_JPEG_QUALITY, 75}
            );

            std::string part =
                "--frame\r\n"
                "Content-Type: image/jpeg\r\n"
                "Content-Length: " + std::to_string(jpeg.size()) +
                "\r\n\r\n";

            if (send(
                client_sock,
                part.c_str(),
                part.size(),
                MSG_NOSIGNAL
            ) <= 0) {
                break;
            }

            if (send(
                client_sock,
                jpeg.data(),
                jpeg.size(),
                MSG_NOSIGNAL
            ) <= 0) {
                break;
            }

            if (send(
                client_sock,
                "\r\n",
                2,
                MSG_NOSIGNAL
            ) <= 0) {
                break;
            }

            std::this_thread::sleep_for(
                std::chrono::milliseconds(33)
            );
        }

        camera.release();
    }

    // 메인 웹페이지
    else {

        std::string html = read_html();

        send_response(
            client_sock,
            "text/html; charset=utf-8",
            html
        );
    }

    close(client_sock);
}

int main(int argc, char* argv[]) {

    signal(SIGPIPE, SIG_IGN);

    // 해상도 설정
    if (argc == 3) {

        int width = std::atoi(argv[1]);
        int height = std::atoi(argv[2]);

        if (width <= 0 || height <= 0) {
            std::cerr << "잘못된 해상도 설정\n";
            return 1;
        }

        g_frame_width = width;
        g_frame_height = height;
    }
    else if (argc != 1) {
        std::cerr << "사용법: " << argv[0] << " [가로] [세로]\n";
        return 1;
    }

    // 서버 시작 전 카메라 대기 상태 설정
    {
        std::ofstream signal_file(SIGNAL_FILE);
        if (!signal_file.is_open()) {
            std::cerr << "카메라 상태 파일 생성 실패\n";
            return 1;
        }

        signal_file << "0";
    }

    std::cout
        << "서버 시작 (포트: " << PORT
        << ", 해상도: " << g_frame_width
        << "x" << g_frame_height << ")\n";

    int server_fd = socket(AF_INET, SOCK_STREAM, 0);

    if (server_fd < 0) {
        std::cerr << "소켓 생성 실패\n";
        return 1;
    }

    int option = 1;

    setsockopt(
        server_fd,
        SOL_SOCKET,
        SO_REUSEADDR,
        &option,
        sizeof(option)
    );

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(PORT);

    if (bind(
        server_fd,
        (struct sockaddr*)&address,
        sizeof(address)
    ) < 0) {
        std::cerr << "포트 연결 실패\n";
        close(server_fd);
        return 1;
    }

    if (listen(server_fd, 5) < 0) {
        std::cerr << "서버 대기 설정 실패\n";
        close(server_fd);
        return 1;
    }

    // 센서 시작
    SensorManager sensor;

    if (!sensor.Start()) {
        std::cerr << "센서 초기화 실패\n";
        close(server_fd);
        return 1;
    }

    g_sensor_manager = &sensor;

    std::cout << "센서 및 CCTV 서버 작동 중\n";

    // 클라이언트 요청 대기
    while (true) {

        int client_sock = accept(
            server_fd,
            nullptr,
            nullptr
        );

        if (client_sock >= 0) {
            std::thread(
                handle_client,
                client_sock
            ).detach();
        }
    }

    return 0;
}
