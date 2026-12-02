## Embedded-CCTV-Project
라즈베리파이 기반 초음파 센서, 버저, 웹 스트리밍이 포함된 cctv 프로젝트

# CCTV_stream.cc 파일 사용법
**코드의 순서:**
## 1. 초기대기 (`Signal = 0`) 
* 외부프로그램/ 서버 시작: /tmp/cam_signal 의 값이 0
* 브라우저(`index.html`): 접속 직후 검은화면을 띄우고 1초마다 `GET/status` 요청으로 서버에 현재 신호를 확인

## 2. 송출 트리거(`Siganal = 1` 수신)
* 외부 프로그램: 특정 이벤트 발생 시(객체 인식 신호) /tmp/cam_signal에 `1`을 기록
* 브라우저 : 다음 1초 폴링에서 /tmp/cam_signal에 기록된 1을 인식하고 화면상태를 `송출 중`으로 전환
`<img>`의 `src`를 `/stream`으로 설정하여 스트림 연결 요청 및 하단 스트림 종료 버튼 노출
# 3. 
