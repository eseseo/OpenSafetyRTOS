# Software implementation and release evidence gaps

Engineering verification update, 2026-12-09. Scope covers
SSRS v1.2, the host test suite and the AN386 QEMU images. The intended product
claim covers the SafetyFunction monitor over a QM FreeRTOS kernel. A claim
covering safety-rated scheduling or IPC would require separate requirements,
implementation assurance and assessment for those services.

| SSRS group | Evidence available | Evidence or implementation still needed for release |
| --- | --- | --- |
| 001–003 watchdog | Host checkpoint tests and AN386 two-stage watchdog reset after a stalled safety ISR. A delayed complete pass latches the kick inhibit, clears the output and triggers a Level 3 reset | Select and integrate the independent watchdog. Demonstrate timeout and restart on the target. Review the AN386 pass schedule against SSR-002 and establish the WCRT and FTTI bounds. |
| 004–009 partitioning | Simulated MPU write/readback and shadow comparison. AN386 peripheral access is privileged. An unprivileged timer read raises MemManage and resets the CPU. QEMU checks VTOR and the table CRC each monitor cycle and demonstrates a Level 3 reset after relocation. A privileged IRQ samples A/B/A stacks and all eight MPU regions. A synchronous copy backend records allowed and rejected DMA requests in the fixture. | Production linker map, production timer and DMA configuration ownership, device-level DMA validation, and validation of the registered task maps against the product linker layout. Verify the effective permissions on the selected MCU. |
| 010–013 timing and safe states | IRQ8 runs during a FreeRTOS critical section on AN386. Tests observe Level 2 clearing the FPGA output during a permanent scheduler stall, plus CPU restart after the safety ISR also stalls. | Physical safe-output behavior and readback, production fault recording, and measured worst-case reaction time. |
| 014–019 communication | Header and payload CRC, strict next-sequence, commit marker, time and schema checks, one monitored channel, consecutive failures and recovery tests. | Enforce the sole communication path on target. Confirm per-channel identity, publication cadence, coordinated reset/slot clearing and single-core single-writer assumptions for each integration. |
| 020–023 startup and reset | AN386 boot checks a post-link image CRC and runs March C- over working SRAM before stack use. Five SRAM read phases and two ROM corruption cases exercise boot rejection. A retained CRC-protected record tracks watchdog and brown-out counts. A QEMU test observes two Level 2 boots, a third watchdog reset leading to Level 3, and the latch surviving a software reset. | Production reset-cause acquisition, retention across brown-outs, power-on classification and target memory coverage. QEMU uses an NMI witness for cause attribution. The test stores the expected CRC alongside the image and reports POST failures through semihosting. |
| 024–027 clock and power | SSR-024/025 host tests cover ±4.9%, ±5.0% and ±5.1%, stalled counters, wrap and fault streak recovery. A dedicated AN386 timer ISR compares Timer1 with an injected reference, inhibits the modeled output on the first deviation and observes a CPU restart on the third consecutive deviation. A synthetic high-priority BOD interrupt inhibits the output and resets the CPU. The boot logger recovers a second reset during a slot write. | Independent hardware reference, product timing and voltage thresholds, actual NVM durability and hardware power-cut tests. |

The AN386 timing configuration treats the 10 ms safety period as the budget.
IRQ8 runs a complete checkpoint pass every 2 ms. Only the end of a complete
pass may refresh the watchdog; the maximum elapsed interval is 5 ms. Timer1
samples time again after the checks. The first interval starts at timer start;
production startup timing must include the interval from hardware arming.
The 100 ms reset timeout and simulated output timing still need product FTTI
allocation. Instruction-count virtual time in QEMU supplies repeatable fault
ordering and does not measure target WCET.

For SSR-026/027 the adapter must initialize the retained intent on confirmed
cold provisioning, reserve a fresh erased slot, and supply a trusted event
timestamp before arming the interrupt. Boot replays pending intent before QM
startup and applies the existing abnormal-reset policy. The saved count uses
its saturation limit of three. If a hardware BOR has destroyed the intent,
the slot is full, or recovery reports an error, keep outputs inhibited.
Product integration must provide slot allocation, exhaustion and wear policy,
durable writes with readback, and enough hold-up time for cause capture.
The AN386 fixture uses IRQ9 and retained SRAM for the storage adapter.
The host test interrupts individual word writes and checks that retry leaves
the prior committed slot intact. Neither fixture models EEPROM programming
or physical power loss.

## SSR-009 evidence on AN386

The privileged verifier installs peripheral protection before QM startup.
The [AN386 monitor](../../hal/mps2/mpu_monitor.c) captures the control register
and fixed regions 4–7 at that point and verifies the snapshot CRC on each
monitor pass. Before scheduler startup, register the original stack and
memory descriptors for each static task, including idle. The pinned
ARM_CM4_MPU port computes each expected map from those descriptors. The
initialization check compares the saved TCB registers with the generated
maps and seals the table together with the fixed map. Each stable IRQ8
sample checks every registered TCB, matches the active TCB to its task or
system-call stack using PSP, then compares all eight live regions.
A saved-map mismatch or unrecognized task/stack requests Level 3.

The AN386 monitor also checks each fixed priority against registration,
the ready bitmap, list structure and unique task membership across ready,
delayed and suspended lists. The current task must be ready at the highest
ready priority. See [scheduler fault tests](ARM_VENDOR_QA.md) for assumptions
and sampling limits. An inconsistent list during SysTick, SVC, a pending
switch or scheduler suspension shares the one-pass deferral below.

During PendSV the selected TCB, PSP and MPU may describe different tasks.
One overlapping IRQ8 defers the pass and withholds the watchdog refresh.
Two consecutive overlaps request Level 3. The 2 ms fixture can therefore
wait two timer intervals for a stable sample, plus delivery jitter. Validate
that delay, the 5 ms watchdog bound and the per-task scan cost on the product.
This sampling cannot detect every change reversed between interrupts.
Registration closes at initialization. The integration assumes static task
lifetimes and immutable region descriptors. Product review must validate
the generated maps independently of the port that programs them.

| CTest | Injection and observed response |
| --- | --- |
| `qemu_dynamic_mpu_repair` | A linker wrapper forces IRQ8 between TCB selection and MPU reload. After deferral, two alternating writers exercise all four slots. Nine injections cover a peer base, mailbox permissions, an enabled unused slot and stack permissions. The test checks readback, per-slot counts, Level 1 and Level 2 with output inhibition on the third slot 0 fault. |
| `qemu_saved_mpu_reset` | The privileged verifier changes the inactive publisher's saved stack permissions. The timer detects the mismatch while the verifier is still running. A retained witness confirms Level 3 output inhibition and restart. |
| `qemu_mpu_repair_escalation` | The privileged task changes region 4 access permissions before each of three IRQ8 samples. The test checks readback, per-region occurrence count, Level 1 twice and Level 2 with output inhibited on the third sample. |
| `qemu_mpu_repair_failed_slot_3`, `qemu_mpu_repair_failed_slot_4` | Clear execute-never on the active stack or peripheral mapping. After one verified repair write, a test hook clears the same bit before readback. The first IRQ8 must request Level 3 with one recorded mismatch, the bit still clear and output inhibited. A retained witness confirms the restart. |
| `qemu_mpu_shadow_corruption` | Flip a bit in the sealed peripheral descriptor, preserving its original CRC and the live registers. The first IRQ8 must request Level 3 before any slot 4 repair, with the original peripheral permissions intact and output inhibited. The next boot verifies the reset witness. |
| `qemu_mpu_control_reset` | The privileged task changes HFNMIENA while leaving the MPU enabled. The normal monitor requests Level 3. A retained witness confirms output inhibition and reboot. |

The fixture counts repeated faults by slot since boot. A bad snapshot CRC,
control mismatch or failed repair readback requests Level 3. The QEMU fault images exercise the normal comparison and reset paths.
The write-failure hook emulates a failed readback after a successful write.
Physical register faults and memory corruption still require target tests.
Detection assumes that the timer, ISR code and exception stack remain usable.
Review the per-slot counting policy and reset response against SSR-009 before
release.

## Static analysis

The initial Cppcheck 2.20.0 scan found **183 MISRA C:2012 diagnostics and
4 other style diagnostics** in project code. Included FreeRTOS style diagnostics are reported separately
in XML (418 locally and 414 on Ubuntu in the initial runs). The [disposition register](MISRA_DEVIATIONS.md) tracks all 187 original
findings and six additional diagnostics. After 92 fixes, 99 MISRA and two
callback diagnostics remain. All deviation requests await review. For example, rule 17.3 reports include compiler intrinsics
and inline assembly that need manual review against the target compiler.

The [checker](../../tools/qa/check.py) scans C sources under kernel/safety/src,
arch/arm-cortex-m/src and hal/mps2 and the headers they include. It models one
C99 ARM32 ASIL-D configuration. The standard headers stdint.h, stddef.h and
stdbool.h use Cppcheck's model. Assembly, other configurations, standalone
test sources and the full FreeRTOS source tree are outside this scan.
FreeRTOS compilation is excluded from the project warning-as-error policy.

- Every run checks detection of rule 15.5 and an out-of-bounds access.
  Missing project includes, unexpected non-style diagnostics and analyzer
  failures stop the check with exit code 2.
- Normal mode compares file, diagnostic ID, trimmed source line and occurrence
  count with [findings.txt](../../tools/qa/findings.txt). Any difference exits
  with code 1. Identical lines within a file are indistinguishable. Review the
  diff and delete resolved entries and update dispositions.csv in the same change as the fix. Do not
  refresh the list automatically. The list grants no deviations.
- Strict mode also exits with code 1 for any remaining project finding.
  Keep the XML, findings and summary from build-qemu/qa locally or download
  the cortex-m4-qa artifact from CI. Use the pinned tool build in
  [ci.yml](../../.github/workflows/ci.yml) to reproduce the scan.

The consecutive watchdog reset test failed on the Ubuntu runner with QEMU
8.2.2 and passed with 10.2.1 using the same compiler version. CI runs CTest
in Ubuntu 26.04 and logs the emulator version. Local validation used QEMU
11.0.0. The 8.2.2 failure remains unresolved.

Release work includes disposition of each finding, review of dependencies,
rule coverage mapping, analysis of rules outside the addon's coverage,
approved deviations and tool qualification. A green regression run alone
does not establish MISRA compliance or ASIL-D readiness.

## Verification baseline

[ARM execution traces and FreeRTOS diagnostics](ARM_VENDOR_QA.md)

Host CTest passed 12 executables. Seventy-one AN386 tests cover scheduler corruption, ACL corruption and failed permission changes, privileged and unprivileged kernel calls, MPU stack bounds, registration guards, repeated PendSV sampling, watchdog readback, synthetic null frames, injected publish failures, HAL input and IRQ priority rejection, the target MPU backend and HardFault reset, boot, uncreated task rejection, interrupt-table relocation, permanent stalls, peripheral isolation, mailbox protocol faults, repeated watchdog resets, A/B/A MPU and DMA checks, region repair, failed repair readback, shadow corruption, control-register mismatch, late checkpoint completion, clock drift, BOD journal recovery and seven POST rejection cases. Apple LLVM 21.0.0 host instrumentation at -O0 measured 965/965 lines,
417/418 branches and 131/131 MC/DC conditions across the compiled kernel and
architecture sources. ARM-only code, HAL, assembly, FreeRTOS and integration
firmware are outside those host figures. The separate Arm GCC 15.2.1
QEMU run measured 704/704 branch outcomes and 704/704 masking MC/DC
condition outcomes across first-party C files. The separate [FreeRTOS C coverage run](FREERTOS_MCDC.md)
measured 1035/1052 masking MC/DC outcomes. All 17 remaining outcomes are
retained in the denominator pending independent review. See [scope and limits](ARM_VENDOR_QA.md) for separate FreeRTOS C and Thumb results and the AN386 object ACL tests and remaining product policy review. The host tests now exercise early fault recording before state-manager binding,
MPU shadow rejection and disabled slots, optional MPU barrier and notification
hooks, and watchdog missed-cycle saturation.

One host branch outcome remains in the denominator pending independent review. The ARM test injects this error using a linker wrapper. The previous RBAR guard ordering and its reachability proof are documented in [ARM QA](ARM_VENDOR_QA.md).

| Function and outcome | Reachability under the current implementation |
| --- | --- |
| `safety_channel_send`, publisher returns an error after sender validation | With the documented immutable channel binding, the slot and local frame pointers are valid and the checked length is copied directly into the frame. These satisfy every parameter check in the current publisher. Reassess if the publisher gains another failure mode. |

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
