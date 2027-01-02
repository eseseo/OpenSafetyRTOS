# OpenSafetyRTOS 소프트웨어 고장 형태 및 영향 분석

OSR-FMEA-001 · 0.3 · 2027-01-02 · AN386 기준 검토안 · **전 항목 Open**

## 1. 범위

SafetyFunction과 QM 경계에서 잘못된 상태를 정상으로 판단하거나 출력 차단이 늦어지는
경우를 분석한다. 전용 타이머 ISR 모델은 [ADR-005](../../docs/ADR-005-privilege-and-mpu-integrity.md)를
따른다. [추적표](TRACEABILITY.md)의 FMEA 번호로 관련 SSR, 소스 및 CTest를 찾는다.

## 2. 영향 판정

차량 수준 영향은 [HARA](HARA.md)와 제품 기능에 따라 달라진다. 기존 001–005의 S3
가정을 보수적으로 유지하며 추가 행도 중대 위해 가능성을 열어 둔다. 시험 건수로 고장률,
진단 커버리지나 잔여 위험의 허용 여부를 추정하지 않는다. 제품별 재평가 전 종결하지 않는다.

## 3. 고장별 분석

| ID | 원인과 고장 형태 | 국소 영향 → 최종 영향 | AN386 검출·대응 근거 | 남은 위험과 종결 시험 |
|---|---|---|---|---|
| FMEA-001 | 쓰기 중단, 전송 손상, 순번 누락 또는 오래된 값 | 잘못된 샘플 채택 → 제어 오류 | 완료 표시·순번·CRC·시각·스키마 검사, 실패 시 미채택과 연속 오류 정지 | 형식상 유효한 오측정은 통과할 수 있다. 독립 신호 대조와 재기동 동기화 시험 |
| FMEA-002 | MPU 설정·기준 사본·저장 문맥 손상 | 권한 확장 → 감시 상태 손상 | 접근 예외, 영역 대조와 복구 후 재검사, 기준 손상·복구 실패 시 리셋 | 두 검사 사이 일시 손상과 동시 기준 손상. 실제 링크 맵과 모든 전환 확인 |
| FMEA-003 | QM 정지, 인터럽트 마스크 장기 유지 | 감시 또는 데이터 공급 중단 → 출력 지속 | IRQ8 실행, 데이터 지연 정지, ISR 정지 시 Watchdog 리셋 | 공통 클록·전역 마스크 영향. 최악 부하에서 독립 감시 경로 시험 |
| FMEA-004 | 잘못된 타임아웃, 미완료 검사 후 갱신, 잠금 불량 | 리셋 지연 또는 반복 → 제어 불능 | 설정 읽기, 완료 비트와 시간 검사, 늦은 갱신 억제 | 다른 특권 쓰기와 초기화 창. 최초·마지막 갱신 및 독립 리셋 측정 |
| FMEA-005 | 스택 크기 부족 또는 잘못된 저장 PSP | 인접 객체 손상 → 예외 처리 실패 | 등록 스택 경계와 저장 영역 확인, 저장 설정 오류 리셋 | 실제 오버플로 검출 보장 없음. 중첩 IRQ·FP 포함 최대 스택 사용량과 보호 영역 검증 |
| FMEA-006 | 벡터 주소·내용 변경, 타이머 접근 설정 오류 | 감시 IRQ 누락 → 오류 검출 지연 | VTOR와 CRC 검사, 주소 변경·예약 워드 변경 시 Level 3, 비특권 타이머 읽기 거부 | 감시 IRQ 자체가 사라지면 검사 불능. 독립 Watchdog과 출력 차단 시험 |
| FMEA-007 | 범위 넘침, 비동기 DMA 재설정 | 보호 데이터 덮어쓰기 → 잘못된 판정 | 범위 검증 실패 시 모의 전송 미호출 | 다른 버스 마스터와 진행 중 전송. 하드웨어 차단과 완료 시점 주소 대조 |
| FMEA-008 | 콜백 누락, 잘못된 단계 하향, 정지 지연 | 상태와 출력 불일치 → 위험 출력 유지 | 초기화 검사, 단계 전이·통보 순서·정지 고정 및 재부팅 관측 | 콜백 자체 정지와 출력 고착. 실제 부하 피드백·보조 차단 확인 |
| FMEA-009 | 부팅 코드 또는 작업 RAM 손상 | 잘못된 초기 상태 → 오류 상태로 기동 | 이미지 CRC 및 March C- 오류 시 기동 거부 | 검사 코드·기준값 동시 손상과 보존 RAM. 독립 기준과 주소 범위 대조 |
| FMEA-010 | 리셋 원인 손실·누계 파손 | 반복 재시작 오판 → 조기 재가동 | CRC 보호 이력과 3회 경계, 소프트 리셋 후 고정 확인 | 전원 상실·복합 원인. 부팅 순서별 보존과 초기화 검증 |
| FMEA-011 | 발진기 편차·카운터 정지 | 시간 기준 왜곡 → 지연 오류 은폐 | 편차·순환·반복 검사, 첫 이상 정지와 연속 세 번째 리셋 | 공통 주파수 변경은 상대 비교에서 누락 가능. 독립 발진기와 계측 오차 확인 |
| FMEA-012 | 저전압 중단, 로그 쓰기 도중 전원 상실 | 미완료 기록 → 재시작 허용 오류 | 합성 BOD와 쓰기 도중 리셋 후 복원 | 보존 의도 소실·슬롯 소진. 전압별 중단 시험과 기록 불능 시 차단 확인 |
| FMEA-013 | 스케줄러 목록·우선순위·객체 권한 불일치 | 잘못된 태스크 또는 권한 사용 → 데이터 손상 | 스케줄러 17건, ACL 10건의 차단·리셋 시험 | 감시 전 사용, 슬롯 재사용, 성공과 NULL 핸들 동시 반환. 객체 공개 전 유효성·회수 정책 검증 |

## 4. 종속 고장

002와 005·013은 동일 SRAM과 특권 실행 환경, 003·004·006·011은 시간과 인터럽트,
008·010·012는 전원과 리셋에 의존한다. [FFI 분석](FFI_ANALYSIS.md)의 결합 시험을
함께 검토한다. 단일 시험의 성공을 다른 고장 조합에 전용하지 않는다.

## 5. 변경 및 판정

[추적표](TRACEABILITY.md)와 함께 수정한다. 변경된 고장마다 원인, 검출 전 영향,
측정한 최악 반응, 남은 위험, 담당자와 독립 검토 기록을 연결한다. 펌웨어 담당자는 코드와
시험, 통합자는 실제 출력과 시간, 안전 책임자는 잔여 위험 판정을 맡는다.

## 6. Revision History

| Version | Date | Author | Changes |
|---|---|---|---|
| 0.1 | 2026-04-18 | Safety Engineer | Initial draft with 5 seed entries |
| 0.2 | 2026-07-02 | Safety Engineer | §5 Coverage Matrix reconciled with approved OSR-SSRS-001 module allocation (placeholder IDs SSR-010~014 replaced with SSR-xxx-WDG/MPU/FSM/MBX mapping); added ADR-005 references (privilege model, independent-timer ISR execution) and re-evaluation note for FMEA-003. Per OSR-CR-ARCH-001 F-11. |
| 0.3 | 2027-01-02 | Engineering | Reconcile the IRQ model and add AN386 evidence and residual checks. |

---

*All FMEA entries must be reviewed and approved by @safety-team before status can be set to Closed. The FMEA is part of the certification evidence package and is subject to ISA review.*
