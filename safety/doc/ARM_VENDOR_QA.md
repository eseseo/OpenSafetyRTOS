# AN386 ARM 실행 추적과 FreeRTOS 의존성 검토

대상은 FreeRTOS-Kernel V11.3.1의 GCC ARM_CM4_MPU 포트와 Cppcheck 2.20.0이다.
저장소 루트에서 `sh tools/qa/run.sh`를 실행한다. 결과는 로컬 build-qemu/qa
또는 GitHub Actions의 cortex-m4-qa 아티팩트에서 확인한다.

## 두 정적 분석 결과의 해석

[검사 코드](../../tools/qa/freertos.py)는 freertos.csv에 검사 구분, 파일,
행, 열, 규칙, 심각도, 검토 항목, 원문을 기록한다. 두 검사는 같은 헤더를
포함할 수 있으므로 합산하지 않는다.

- included는 자체 C 소스 검사에서 보고된 외부 헤더 지적이다. 기존 Ubuntu
  CI의 414건과 macOS의 418건이 이 범위다. 원본은 cppcheck.xml에 있다.
- kernel은 컴파일 데이터베이스에서 가져온 커널 및 포트 C 파일 11개를
  별도로 분석한 결과다. 원본은 freertos.xml에 있다. Cppcheck에는 ARM32,
  하드웨어 FPU, 선택한 포트와 FreeRTOSConfig.h 경로를 지정한다. 컴파일러의
  모든 내장 정의와 최적화 동작을 재현하지 않는다.
- GCC의 -MM 결과에 없는 파일은 outside-compiler-input으로 표시한다.
  다른 MCU 포트와 선택하지 않은 C 라이브러리용 헤더도 보고서에 남긴다.
  헤더가 포함됐더라도 개별 조건부 코드가 활성화됐다는 뜻은 아니다.

### 헤더 지적 판정

로컬 418건 중 44건, Ubuntu CI 414건 중 40건은 다른 포트 또는 라이브러리 헤더였다. 나머지 374건의
검토 기준은 다음과 같다. 숫자는 해당 환경의 분석 결과이며 허용 한도가 아니다.

| 건수 | 대상 | 판정과 남은 검증 |
|---:|---|---|
| 326 | 2.5 | 공개 매크로 사용처를 구성별로 확인한다. 단일 번역 단위에서 미사용이라는 이유로 삭제하지 않는다. |
| 17 | 2.3, 2.4 | 형식과 태그의 실제 소비자를 커널 및 통합 코드에서 확인한다. |
| 18 | 20.2, 20.7 | deprecated_definitions.h의 호환성 정의 및 portmacro.h의 선언 인자와 표현식 인자를 따로 검토한다. |
| 7 | 17.3, 2.7 | 인라인 어셈블리 5건과 피연산자로 참조하는 인자 2건은 오탐 후보다. 컴파일러별 생성 명령을 대조한다. |
| 1 | 12.3 | portmacro.h의 두 지역 변수 선언을 구분하는 쉼표다. 쉼표 연산자로 보고한 오탐 후보다. |
| 3 | 10.4 | MPU 배열의 크기 계산 2건과 IPSR의 0 비교 1건이다. 정수 형식과 표현 범위를 검토한다. |
| 2 | 19.2 | StaticQueue_t의 공개 저장소 배치에 사용된 같은 union의 두 위치다. 커널의 실제 크기와 정렬을 검증한다. |

### 커널 소스의 우선 검토 항목

- [mpu_wrappers_v2.c](https://github.com/FreeRTOS/FreeRTOS-Kernel/blob/3a22924e0a9ddbbc8b0758881c33b3422a5cc20d/portable/Common/mpu_wrappers_v2.c#L4900)의
  MPU_xStreamBufferGetStaticBuffers는 내부 핸들을 같은 래퍼에 다시 전달한다.
  기존 ELF에서 심볼을 확인했다. AN386은 전용 메일박스를 쓰므로
  configUSE_STREAM_BUFFERS를 0으로 설정했다. 스트림과 메시지 버퍼를 사용하는
  구성에는 이 조치를 그대로 적용할 수 없다. 재활성화 전에 상위 소스의 수정과
  정상 및 잘못된 핸들 시험을 확인해야 한다. 원본 커널은 수정하지 않았다.
- [tasks.c](https://github.com/FreeRTOS/FreeRTOS-Kernel/blob/3a22924e0a9ddbbc8b0758881c33b3422a5cc20d/tasks.c#L3604)의
  IDLE 이름 복사에서 인덱스 6 접근이 보고됐다. 기본 문자열은 인덱스 4에서
  널 문자를 복사한 직후 루프를 종료한다. 해당 위치와 종료 조건이 일치하는
  한 건을 idle-terminator-review로 남긴다. 심각도 error는 원본에 유지한다.
  구성과 소스가 바뀌면 재검토한다.
- 그 외 비스타일 진단, 재귀 진단 17.2 및 시험 ELF의 위 래퍼 재등장은 실패 처리한다.
  표준 C 헤더 모델에 해당하는 누락 안내는 XML에 보존한다. 일반 스타일 지적은
  분류와 집계까지만 수행한다. 별도의 변경 차단이나 예외 승인이 적용되지 않는다.
  포인터 변환과 정수 형식부터 [공급사 근거](https://github.com/FreeRTOS/FreeRTOS-Kernel/blob/3a22924e0a9ddbbc8b0758881c33b3422a5cc20d/MISRA.md)를
  실제 코드, 컴파일러 및 제품 구성에 대조해야 한다.

## ARM 진입점 커버리지

[추적 도구](../../tools/qa/arm_coverage.py)는 CTest의 21개 시험을 다시 실행한다.
QA 빌드의 ELF 함수 형식(STT_FUNC)과 -g1 소스 위치를 대조해 자체 커널, HAL, ARM 포트의 링크된 텍스트 진입점과
Reset_Handler, osr_march_ram, osr_ram_failure, osr_rom_failure를 고른다.
QEMU의 exec,nochain 로그에서 해당 주소로 시작하는 실행 블록을 찾는다.
개별 시험의 입력 ELF 해시, 주소, 진입 여부는 arm-entries.csv에 기록한다.
ROM 변조 시험 해시는 손상 주입 전의 원본 ELF를 식별한다.

arm-summary.txt는 파일과 심볼 이름을 기준으로 여러 이미지의 관측 결과를 합친다.
같은 주소를 쓰는 예외 별칭은 하나로 센다. 하나의 예외 실행으로 나머지 예외까지
검증됐다고 판단할 수 없다. 로컬 Arm GCC 15.2와 QEMU 11에서 76/76이었다.
컴파일러에 따라 인라인 처리와 생성된 심볼 수가 달라진다. 별도 심볼이 없는
인라인 코드, 최적화로 제거된 코드, FreeRTOS, 일반 시험용 C 코드는 분모에서 빠진다.
진입 관측으로 함수 완료, 분기, MC/DC, WCET 또는 실기 동작을 보증할 수 없다.

qemu_arch_mpu_hardfault는 스케줄러 시작 전 전용 이미지에서 MPU를 설정하고,
비활성 슬롯의 베이스 주소 변조, 복원 결과와 다음 무결성 검사를 확인한다.
이후 UDF 명령으로 HardFault를 유발한다. 예외 기록의 유효 표시, CFSR과 HFSR,
저장된 PC, Level 3 통보와 재시작 후 증거를 검사한다. 다른 이미지의 벡터 구성은
유지한다. CI는 각 이미지의 부팅 추적과 주요 진입점, 자체 C 파일별 심볼 존재를
검사하며 미관측 심볼은 요약에 표시한다.
