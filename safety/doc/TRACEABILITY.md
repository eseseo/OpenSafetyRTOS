# 소프트웨어 안전 요구사항별 시험 근거

[SSRS §4](SSRS.md)의 FSR 연결을 이어 받는다. 각 행은 설계상 확인할 동작, 저장소 내 구현,
실행할 CTest 이름, [고장 분석](FMEA_TEMPLATE.md), 남은 판정 조건 순이다.
구현 열의 파일은 저장소 기준이며 시험 펌웨어는 AN386 예시다. 같은 시험이 여러 행에
기여할 수 있다. 시험 등록 여부와 실제 실행 결과는 구분한다. 아래 전 행은 제품 승인 전이다.

| 요구사항 | 설계와 확인할 동작 | 구현 | CTest | FMEA | 제품 적용 전 확인 |
|---|---|---|---|---|---|
| SSR-001-WDG | 설정 후 활성·잠금·주기 읽기 확인 | hal/mps2/safety_io.c | qemu_wdg_readback qemu_stall_output_watchdog_reset | FMEA-004 | 첫 갱신 생략 시 독립 리셋 시각 |
| SSR-002-WDG | 완료한 검사만 갱신하고 지연 시 차단 | kernel/safety/src/watchdog.c | test_watchdog qemu_watchdog_late_pass | FMEA-004 | 주기 정의와 WCRT·FTTI 배분 |
| SSR-003-WDG | 재설정 거부와 잠금 확인 | hal/mps2/safety_io.c | qemu_hal_rejection qemu_wdg_readback | FMEA-004 | 전 링크 이미지에서 무단 해제 경로 부재 |
| SSR-004-MPU | 태스크 공개 전 영역 초기화·스택 대조 | arch/arm-cortex-m/src/mpu.c hal/mps2/mpu_monitor.c | test_mpu qemu_mpu_boundaries qemu_mpu_task_switch | FMEA-002 FMEA-005 | 제품 맵과 스택 여유 |
| SSR-005-MPU | 금지 접근의 예외 처리와 리셋 | arch/arm-cortex-m/src/fault_handlers.c | test_fault qemu_arch_mpu_hardfault qemu_qm_timer_access_denied | FMEA-002 | MemManage와 HardFault 실제 연결 |
| SSR-006-MPU | VTOR와 벡터 CRC 독립 대조 | kernel/safety/src/ivt_monitor.c tests/integration/qemu-cortex-m4/boot_test.c | test_ivt qemu_ivt_level3_reset qemu_ivt_crc_reset | FMEA-006 | 벡터 위치·첫 검출 지연 |
| SSR-007-MPU | 안전 타이머 접근을 특권으로 제한 | tests/integration/qemu-cortex-m4/boot_test.c | qemu_qm_timer_access_denied | FMEA-006 | 모든 물리 별칭과 버스 마스터 |
| SSR-008-MPU | 요청 범위 이탈 시 복사 중단 | kernel/safety/src/dma_guard.c | test_dma_guard qemu_mpu_task_switch | FMEA-007 | 실제 DMA 소유권·비동기 완료 |
| SSR-009-MPU | 동적·고정 영역 대조 및 복구 재검사 | hal/mps2/mpu_monitor.c arch/arm-cortex-m/src/mpu.c | qemu_mpu_repair_matrix qemu_mpu_shadow_corruption qemu_saved_mpu_reset qemu_mpu_repair_failed_slot_3 qemu_acl_lost_reset | FMEA-002 FMEA-013 | 전환 유예 중 상태 사용 위험 |
| SSR-010-FSM | IRQ8에서 감시 실행 | hal/mps2/safety_timer.c tests/integration/qemu-cortex-m4/boot_test.c | qemu_stall_output_watchdog_reset qemu_sched_current_reset | FMEA-003 FMEA-013 | 전체 인터럽트 마스크 시간 |
| SSR-011-FSM | 일시적 오류 후 정상 주기 복귀 | kernel/safety/src/safe_state.c kernel/safety/src/channel_monitor.c | test_safe_state test_channel_monitor | FMEA-008 | 허용 가능한 성능 저하 |
| SSR-012-FSM | 제어 정지 통보와 QM 정지 요청 | kernel/safety/src/safe_state.c | test_safe_state qemu_stall_output_watchdog_reset | FMEA-008 | 실제 정지 확인 및 WCET |
| SSR-013-FSM | Level 3 통보 후 리셋 요청 | kernel/safety/src/safe_state.c tests/integration/qemu-cortex-m4/boot_test.c | test_fault qemu_mpu_control_reset qemu_ivt_crc_reset | FMEA-008 | 리셋 실패 시 독립 차단 |
| SSR-014-MBX | 등록한 단일 채널과 송신 순번 | kernel/safety/src/channel_monitor.c | test_channel_monitor test_publish_failure qemu_publish_failure | FMEA-001 | 공유 메모리 경로 전수 조사 |
| SSR-015-MBX | 헤더·내용 CRC 대조 | kernel/safety/src/crc32.c kernel/safety/src/mailbox.c | test_crc32 test_mailbox qemu_mailbox_protocol | FMEA-001 | 고객 프레임과 기준 벡터 |
| SSR-016-MBX | 허용 지연 경계 검사 | kernel/safety/src/mailbox.c | test_mailbox test_channel_monitor | FMEA-001 | 시간 기준·최대 지연 |
| SSR-017-MBX | 스키마 및 값 검사 | kernel/safety/src/channel_monitor.c | test_channel_monitor qemu_mailbox_protocol | FMEA-001 | 신호별 정상 범위와 조합 |
| SSR-018-MBX | 오류 시 새 데이터 사용 차단 | kernel/safety/src/mailbox.c | test_mailbox qemu_mailbox_protocol | FMEA-001 | 소비자의 이전 값 폐기 정책 |
| SSR-019-MBX | 연속 실패 시 제어 정지 | kernel/safety/src/channel_monitor.c kernel/safety/src/mailbox.c | test_channel_monitor qemu_mailbox_protocol | FMEA-001 FMEA-008 | 누적 지연과 허용 횟수 |
| SSR-020-BST | 링크 후 CRC와 부팅 이미지 대조 | tests/integration/qemu-cortex-m4/boot_test.c tests/integration/qemu-cortex-m4/image_crc.py | qemu_rom_post_rejection qemu_march_rom_post_rejection | FMEA-009 | 기준 CRC 보관·플래시 범위 |
| SSR-021-BST | 작업 SRAM March 읽기 비교 | tests/integration/qemu-cortex-m4/boot_post.S | qemu_march_control qemu_ram_post_rejection qemu_ram_post_rejection_2 qemu_ram_post_rejection_3 qemu_ram_post_rejection_4 qemu_ram_post_rejection_5 | FMEA-009 | 보존 영역 별도 진단 |
| SSR-022-BST | 거부 시 스케줄러 진입 차단 | tests/integration/qemu-cortex-m4/startup.S tests/integration/qemu-cortex-m4/boot_post.S | qemu_ram_post_rejection qemu_rom_post_rejection | FMEA-009 | 세미호스팅 제거 후 출력 유지 |
| SSR-023-BST | 비정상 리셋 누계와 정지 고정 | kernel/safety/src/reset_history.c | test_reset_history qemu_consecutive_watchdog_resets | FMEA-010 | 원인 플래그 우선순위와 보존 |
| SSR-024-CLK | 기준 카운터와 편차 비교 | kernel/safety/src/clock_monitor.c | test_clock_monitor qemu_clock_drift_reset | FMEA-011 | 기준 클록 독립성과 오차 |
| SSR-025-CLK | 첫 편차 정지와 반복 시 리셋 | kernel/safety/src/clock_monitor.c tests/integration/qemu-cortex-m4/boot_test.c | test_clock_monitor qemu_clock_drift_reset | FMEA-011 | 출력 전환 시간 |
| SSR-026-BOD | 저전압 인터럽트 시 차단 | kernel/safety/src/brownout.c | test_brownout qemu_brownout_log_recovery | FMEA-012 | 전압 강하 중 실행 가능 시간 |
| SSR-027-BOD | 중단된 로그 기록 재개 | kernel/safety/src/brownout.c | test_brownout qemu_brownout_log_recovery | FMEA-012 FMEA-010 | NVM 쓰기 수명·전원 차단 복원 |

## 결과 확인

`python3 tools/qa/traceability.py --host build-host --arm build-qemu`로 연결을 검사한다.
실행 증거는 해당 커밋의 CTest 결과 및 QA 보고서와 함께 보관한다. FSR이나 파일의
존재 검사는 해당 요구의 의미 충족을 판정하지 않는다. 타이밍과 독립성은
[간섭 분석](FFI_ANALYSIS.md), 제품별 인수 조건은 [통합 매뉴얼](INTEGRATION_MANUAL.md)을 따른다.
