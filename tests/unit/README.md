# Unit Tests — Agent-VnV 담당

**ASIL 요건:** SafetyFunction 관련 테스트는 MC/DC 커버리지 100% 필수 (ISO 26262-6 Table 10)

## 빌드/실행 방법 — 독립(standalone) 호스트 프로젝트

본 디렉터리는 **자체 `project()`를 가진 독립 CMake 프로젝트**이다. 메인 빌드 트리는
arm-none-eabi 크로스 컴파일 대상이므로, 호스트에서 실행되어야 하는 단위 테스트는
메인 트리에 포함되지 않는다 (tests/CMakeLists.txt 참조).

```bash
# 저장소 루트에서:
cmake -S tests/unit -B build-host
cmake --build build-host
ctest --test-dir build-host --output-on-failure
```

테스트는 타깃 빌드와 **동일한 소스**(kernel/safety/src, arch/arm-cortex-m/src)를
호스트 gcc로 컴파일한다. 하드웨어 접근은 ops 구조체 주입으로 분리되어 있고,
타깃 전용 코드(레지스터 백엔드, 예외 진입점)는 `__arm__` 가드로 제외된다.

## 시험 및 범위

13개 호스트 시험의 모듈·SSR·검증 동작은 [추적표](../../safety/doc/TRACEABILITY.md)를 참조한다.
ARM 계측 구성은 같은 시험을 개별 이미지로 재빌드한다. test_publish_failure는
호스트에서 해당 실행 파일의 channel_monitor.c에만 시험 발행 함수를 연결하며,
ARM에서는 링크 래퍼를 사용한다. 실패 시 순번을 유지하고 다음 성공 시 순환하는지 확인한다.

저장소 루트에서 Apple LLVM 21로 `bash tools/qa/host_coverage.sh`를 실행하면
build-host/qa/coverage.txt에 결과를 기록한다. 호스트 범위에서 라인 965/965,
분기 418/418, MC/DC 131/131을 측정했다. ARM 전용 코드와 HAL, FreeRTOS는
[별도 측정](../../safety/doc/ARM_VENDOR_QA.md)한다.

## 독립성 원칙

- 테스트 작성자(Agent-VnV) ≠ 코드 작성자(Agent-Safety)
- 테스트 결과는 Agent-QA가 최종 확인 후 증거로 보관
- **한계 고지:** AI 에이전트 간 역할 분리는 ISO 26262-2의 인적 독립성(I1~I3)을
  대체하지 못한다. 상세는 docs/TEAM.md 참조.
