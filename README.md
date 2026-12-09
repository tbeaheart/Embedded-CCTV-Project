## Embedded-CCTV-Project
라즈베리파이 기반 초음파 센서, 버저, 웹 스트리밍이 포함된 cctv 프로젝트

# CCTV_stream.cc 파일 설명(수정되어 사용하지 않음)

**설정 방법**
## 코드 변수
* `CAM_INDEX` : 연결된 웹캠 장치 번호 (`/dev/video0`, `/dev/video3`) 
* `PORT` : 웹 서버 접속 포트
* `DEFAULT_WIDTH`, `DEFAULT_HEIGHT` : 기본 해상도 설정
* `IMWRITE_JPEG_QUALITY`	: JPEG 압축 화질(0~100). 낮추면(50~60) 네트워크 대역폭과 CPU 부하가 줄고, 높이면(85~95) 화질이 선명해짐
* `SIGNAL_FILE`:	(`/tmp/cam_signal`)	외부 프로그램과 신호를 주고받는 IPC 파일 경로. 다중 카메라 운영 시 카메라별 경로 분리 필요
* `FRAME_INTERVAL_MS` : 프레임 전송 간격(ms). CPU 점유율이나 네트워크 대역폭을 아끼려면 66(약 15fps) 또는 100(약 10fps)으로 변경
* `LISTEN_BACKLOG`: listen() 함수의 연결 대기 큐 크기
* `REQ_BUF_SIZE`: 클라이언트 요청 헤더를 읽는 스택 버퍼 크기

**코드의 순서:**
## 1. 초기대기 (`Signal = 0`) 
* 외부프로그램/ 서버 시작: /tmp/cam_signal 의 값이 0
* 브라우저(`index.html`): 접속 직후 검은화면을 띄우고 1초마다 `GET/status` 요청으로 서버에 현재 신호를 확인

## 2. 송출 트리거(`Siganal = 1` 수신)
* 외부 프로그램: 특정 이벤트 발생 시(객체 인식 신호) /tmp/cam_signal에 `1`을 기록
* 브라우저 : 다음 1초 폴링에서 /tmp/cam_signal에 기록된 1을 인식하고 화면상태를 `송출 중`으로 전환
`<img>`의 `src`를 `/stream`으로 설정하여 스트림 연결 요청 및 하단 스트림 종료 버튼 노출
## 3. 실시간 프레임 캡처 및 전송 루프
* C++서버(`Cam_Stream.cc`): `GET/stream` 요청을 받으면 /dev/videoX 장치를 열고 (`cv::VideoCapture`)실행 인자로 받은 해상도를 적용
* 프래임 인코딩 & 송신: `read_signal() == 1`일 동안 약 30fps 간격으로 프레임을 읽어 jpeg로 압축한뒤 HTTP`multipart/x-mixed-replace`형식으로 브라우저에 연속 전송
## 4. 송출 중단 및 자원 해제(Signal = 0 복귀)
* 중단 발생(2가지 경로):
  * 외부 프로그램이 /tmp/cam_signal에 0을 기록할 경우
  * 사용자가 브라우저 하단의 스트림 종료 버튼을 글릭 `POST/stop`-> 서버가 파일(/tmp/cam_signal)에 0을 기록)
