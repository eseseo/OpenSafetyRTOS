# Software implementation and release evidence gaps

Engineering verification update, 2026-12-02. Scope covers
SSRS v1.2, the host test suite and the AN386 QEMU images. The intended product
claim covers the SafetyFunction monitor over a QM FreeRTOS kernel. A claim
covering safety-rated scheduling or IPC would require separate requirements,
implementation assurance and assessment for those services.

| SSRS group | Evidence available | Evidence or implementation still needed for release |
| --- | --- | --- |
| 001–003 watchdog | Host checkpoint tests and AN386 two-stage watchdog reset after a stalled safety ISR. A delayed complete pass latches the kick inhibit, clears the output and triggers a Level 3 reset | Select and integrate the independent watchdog. Demonstrate timeout and restart on the target. Review the AN386 pass schedule against SSR-002 and establish the WCRT and FTTI bounds. |
| 004–009 partitioning | Simulated MPU write/readback and shadow comparison. AN386 peripheral access is privileged. An unprivileged timer read raises MemManage and resets the CPU. QEMU checks VTOR and the table CRC each monitor cycle and demonstrates a Level 3 reset after relocation. A privileged IRQ samples A/B/A stacks and all eight MPU regions. A synchronous copy backend records allowed and rejected DMA requests in the fixture. | Production linker map, production timer and DMA configuration ownership, device-level DMA validation, and reconciliation of FreeRTOS context-switch regions with the static MPU shadow. Verify the effective permissions on the selected MCU. |
| 010–013 timing and safe states | IRQ8 runs during a FreeRTOS critical section on AN386. Tests observe Level 2 clearing the FPGA output during a permanent scheduler stall, plus CPU restart after the safety ISR also stalls. | Physical safe-output behavior and readback, production fault recording, and measured worst-case reaction time. |
| 014–019 communication | Header and payload CRC, strict next-sequence, commit marker, time and schema checks, one monitored channel, consecutive failures and recovery tests. | Enforce the sole communication path on target. Confirm per-channel identity, publication cadence, coordinated reset/slot clearing and single-core single-writer assumptions for each integration. |
| 020–023 startup and reset | AN386 boot checks a post-link image CRC and runs March C- over working SRAM before stack use. Two negative tests observe boot rejection. A retained CRC-protected record tracks watchdog and brown-out counts. A QEMU test observes two Level 2 boots, a third watchdog reset leading to Level 3, and the latch surviving a software reset. | Production reset-cause acquisition, retention across brown-outs, power-on classification and target memory coverage. QEMU uses an NMI witness for cause attribution. The test stores the expected CRC alongside the image and reports POST failures through semihosting. |
| 024–027 clock and power | SSR-024/025 host tests cover ±4.9%, ±5.0% and ±5.1%, stalled counters, wrap and fault streak recovery. A dedicated AN386 timer ISR compares Timer1 with an injected reference, inhibits the modeled output on the first deviation and observes a CPU restart on the third consecutive deviation. | Independent hardware reference, acquisition skew, sampling resolution, product tolerance and response-time validation, supply supervision, brown-out history and hardware fault tests. |

The AN386 timing configuration treats the 10 ms safety period as the budget.
IRQ8 runs a complete checkpoint pass every 2 ms. Only the end of a complete
pass may refresh the watchdog; the maximum elapsed interval is 5 ms. Timer1
samples time again after the checks. The first interval starts at timer start;
production startup timing must include the interval from hardware arming.
The 100 ms reset timeout and simulated output timing still need product FTTI
allocation. Instruction-count virtual time in QEMU supplies repeatable fault
ordering and does not measure target WCET.

## Verification baseline

Host CTest passed 11 executables. Eleven AN386 tests cover boot, interrupt-table relocation, permanent stalls, peripheral isolation, mailbox protocol faults, repeated watchdog resets, A/B/A MPU and DMA checks, late checkpoint completion, clock drift and two POST rejection paths. Apple LLVM 21.0.0 host instrumentation at -O0 measured 794/803 lines,
359/370 branches and 114/114 MC/DC conditions across the compiled kernel and
architecture sources. ARM-only code, HAL, assembly, FreeRTOS and integration
firmware are outside those host figures. The 23 additional condition pairs cover MPU validation (13), channel error
handling (3), mailbox receiver setup (1), safe-state handling (2) and watchdog
guard conditions (4). The 11 uncovered branch outcomes and target-specific
coverage still require analysis and independent review.

To reproduce on macOS with Apple Clang and the matching LLVM tools, run from
the repository root in Bash or Zsh. The fresh directory isolates each run's
profiles. The final command also supports `show -show-mcdc` in place of
`report -show-mcdc-summary` to inspect the executed condition pairs.

```sh
build_dir=$(mktemp -d)
cmake -S tests/unit -B "$build_dir" -DCMAKE_C_COMPILER=clang \
  -DCMAKE_C_FLAGS="-O0 -fprofile-instr-generate -fcoverage-mapping -fcoverage-mcdc"
cmake --build "$build_dir" --parallel
LLVM_PROFILE_FILE="$build_dir/%m-%p.profraw" \
  ctest --test-dir "$build_dir" --no-tests=error --output-on-failure
xcrun llvm-profdata merge -sparse "$build_dir"/*.profraw -o "$build_dir/merged.profdata"
objects=()
for binary in "$build_dir"/test_*; do
  if [[ "$binary" != "$build_dir/test_ivt" ]]; then objects+=(-object "$binary"); fi
done
xcrun llvm-cov report -show-mcdc-summary "$build_dir/test_ivt" "${objects[@]}" \
  -instr-profile="$build_dir/merged.profdata" -ignore-filename-regex='tests/unit/'
```

[제품화 잔여 작업과 완료 기준](RELEASE_READINESS.md)

## Customer delivery

Before declaring a supported release, baseline the MCU, board, compiler,
build options and FreeRTOS revision. Tie each safety requirement to a design,
implementation, verification result and disposition. Supply an integration
safety manual covering the assumptions of use, timer and watchdog ownership,
clock and power sources, safety outputs and acceptance tests. Record tool
qualification evidence, independent reviews and assessment for that baseline.

[Software safety requirements](SSRS.md) · [Assumptions of use](AOU.md) ·
[Safety Case and open points](SAFETY_CASE.md)
