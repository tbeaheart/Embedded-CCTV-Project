#include <opencv2/opencv.hpp>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <fstream>
#include <sstream>
#include <thread>
#include <vector>
#include <csignal>
#include <cassert>
#include <cstdlib>
#include <iostream>

// 코드의 사용법, 변수 사용법은 README.md 파일을 참고

// 기본 설정 상수
constexpr int CAM_INDEX = 0;        // ls /dev/video* 확인 후 0 또는 3으로 변경
constexpr int PORT = 8080;          // Port Setting
constexpr int DEFAULT_WIDTH = 640;  // Video Width
constexpr int DEFAULT_HEIGHT = 480; // Video Hight
const char* SIGNAL_FILE = "/tmp/cam_signal";

int g_frame_width = DEFAULT_WIDTH;
int g_frame_height = DEFAULT_HEIGHT;

int read_signal() {
    std::ifstream f(SIGNAL_FILE);
    int val = 0;
    if (f >> val) return (val == 1) ? 1 : 0;
    return 0;
}

std::string read_html() {
    std::ifstream f("index.html");
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// shortcut: 단일 클라이언트 처리용 경량 HTTP 핸들러 (동시 다수 접속 시 공유 버퍼 구조 필요)
void handle_client(int client_sock) {
    char buf[1024] = {0};
    if (read(client_sock, buf, sizeof(buf) - 1) <= 0) {
        close(client_sock);
        return;
    }
    std::string req(buf);

    if (req.find("GET /status") == 0) {
        std::string body = std::to_string(read_signal());
        std::string res = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: " +
                          std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
        send(client_sock, res.c_str(), res.size(), MSG_NOSIGNAL);
    } 
    else if (req.find("GET /stream") == 0) {
        if (read_signal() != 1) {
            std::string res = "HTTP/1.1 503 Service Unavailable\r\nConnection: close\r\n\r\n";
            send(client_sock, res.c_str(), res.size(), MSG_NOSIGNAL);
            close(client_sock);
            return;
        }

        cv::VideoCapture cap(CAM_INDEX, cv::CAP_V4L2);
        cap.set(cv::CAP_PROP_FRAME_WIDTH, g_frame_width);
        cap.set(cv::CAP_PROP_FRAME_HEIGHT, g_frame_height);

        if (!cap.isOpened()) {
            close(client_sock);
            return;
        }

        std::string header = "HTTP/1.1 200 OK\r\nContent-Type: multipart/x-mixed-replace; boundary=frame\r\n\r\n";
        if (send(client_sock, header.c_str(), header.size(), MSG_NOSIGNAL) <= 0) {
            close(client_sock);
            return;
        }

        cv::Mat frame;
        std::vector<uchar> jpg;
        while (read_signal() == 1) {
            if (!cap.read(frame) || frame.empty()) break;
            cv::imencode(".jpg", frame, jpg, {cv::IMWRITE_JPEG_QUALITY, 75});

            std::string part = "--frame\r\nContent-Type: image/jpeg\r\nContent-Length: " +
                               std::to_string(jpg.size()) + "\r\n\r\n";
            if (send(client_sock, part.c_str(), part.size(), MSG_NOSIGNAL) <= 0) break;
            if (send(client_sock, jpg.data(), jpg.size(), MSG_NOSIGNAL) <= 0) break;
            if (send(client_sock, "\r\n", 2, MSG_NOSIGNAL) <= 0) break;

            std::this_thread::sleep_for(std::chrono::milliseconds(33)); // ~30fps
        }
        cap.release();
    } 
    else {
        std::string html = read_html();
        std::string res = "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: " +
                          std::to_string(html.size()) + "\r\nConnection: close\r\n\r\n" + html;
        send(client_sock, res.c_str(), res.size(), MSG_NOSIGNAL);
    }
    close(client_sock);
}

int main(int argc, char* argv[]) {
    signal(SIGPIPE, SIG_IGN);

    // 실행 인자 파싱: ./cam_server [가로] [세로]
    if (argc == 3) {
        int w = std::atoi(argv[1]);
        int h = std::atoi(argv[2]);
        if (w <= 0 || h <= 0) {
            std::cerr << "사용법: " << argv[0] << " [가로] [세로] (예: 1280 720)\n";
            return 1;
        }
        g_frame_width = w;
        g_frame_height = h;
    } else if (argc != 1) {
        std::cerr << "사용법: " << argv[0] << " [가로] [세로]\n";
        return 1;
    }

    // 자체 검증: 신호 파일 파싱 및 해상도 유효성 체크
    {
        assert(g_frame_width > 0 && g_frame_height > 0);
        std::ofstream t(SIGNAL_FILE); t << "1"; t.close();
        assert(read_signal() == 1);
        std::ofstream t0(SIGNAL_FILE); t0 << "0"; t0.close();
        assert(read_signal() == 0);
    }

    std::cout << "서버 시작 (포트: " << PORT << ", 해상도: " << g_frame_width << "x" << g_frame_height << ")\n";

    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(PORT);

    bind(server_fd, (struct sockaddr*)&addr, sizeof(addr));
    listen(server_fd, 5);

    while (true) {
        int client_sock = accept(server_fd, nullptr, nullptr);
        if (client_sock >= 0) {
            std::thread(handle_client, client_sock).detach();
        }
    }
    return 0;
}
