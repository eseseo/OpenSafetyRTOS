"""Single-boot operand faults via the private stdio QEMU debug channel."""
import re
import signal
import subprocess
import tempfile
from contextlib import contextmanager


def require(ok, detail):
    if not ok:
        raise ValueError(detail)


class Target:
    def __init__(self, proc, image):
        self.proc = proc
        self.image = image
        nm = subprocess.check_output(["arm-none-eabi-nm", image], text=True)
        self.symbols = {name: int(pc, 16) for pc, name in
                        re.findall(r"^([0-9a-f]+) [a-zA-Z] (\S+)", nm, re.M)}
        self.packet("qSupported")
        self.packet("qXfer:features:read:target.xml:0,fff")
        self.packet("?")

    def packet(self, command):
        data = command.encode()
        pipe = self.proc.stdout
        self.proc.stdin.write(b"$" + data + b"#%02x" % (sum(data) % 256))
        self.proc.stdin.flush()
        require(pipe.read(2) == b"+$", command)
        reply = bytearray()
        while (byte := pipe.read(1)) != b"#":
            require(byte and len(reply) < 16384, command)
            reply.extend(byte)
        require(int(pipe.read(2), 16) == sum(reply) % 256, "RSP checksum")
        self.proc.stdin.write(b"+")
        self.proc.stdin.flush()
        return reply.decode()

    def reg(self, n):
        data = self.packet(f"p{n:x}")
        require(len(data) == 8, (n, data))
        return int.from_bytes(bytes.fromhex(data), "little")

    def change(self, n, old, new):
        require(0 <= n <= 12 and old != new and self.reg(n) == old, (n, old, new))
        require(self.packet(f"P{n:x}=" + new.to_bytes(4, "little").hex()) == "OK", n)
        require(self.reg(n) == new, n)

    def word(self, addr):
        return int.from_bytes(bytes.fromhex(self.packet(f"m{addr:x},4")), "little")

    def write(self, addr, old, new):
        require(0x20000000 <= addr <= 0x2000fffc and self.word(addr) == old != new, hex(addr))
        require(self.packet(f"M{addr:x},4:" + new.to_bytes(4, "little").hex()) == "OK", addr)
        require(self.word(addr) == new, addr)

    def stop(self, where):
        pc = self.symbols[where] if isinstance(where, str) else where
        key = f"1,{pc:x},2"
        require(self.packet("Z" + key) == "OK", where)
        stop = self.packet("c")
        require(stop.startswith("T05") and self.reg(15) == pc, (where, stop))
        require(self.packet("z" + key) == "OK", where)

    def code(self, name):
        dump = subprocess.check_output(["arm-none-eabi-objdump", "--disassemble=" + name,
                                        self.image], text=True)
        return [(int(pc, 16), op, args.split("@")[0].strip()) for pc, op, args in
                re.findall(r"^\s*([a-f0-9]+):\s+[a-f0-9]{4}(?: [a-f0-9]{4})?\s+([a-z.]+)\t(.*)", dump, re.M)]


@contextmanager
def boot(cmd):
    def timeout(*_):
        raise TimeoutError("QEMU fault test timed out")

    old = signal.signal(signal.SIGALRM, timeout)
    with tempfile.TemporaryFile() as output, subprocess.Popen(
            [*cmd, "-S", "-gdb", "stdio"], stdin=subprocess.PIPE,
            stdout=subprocess.PIPE, stderr=output) as proc:
        signal.alarm(25)
        try:
            target = Target(proc, cmd[-1])
            yield target, output
            require(target.packet("D") == "OK", "detach")
            require(proc.wait(timeout=15) == 0, "QEMU rejected fault test")
            output.seek(0)
            target.log = output.read()
        finally:
            if proc.poll() is None:
                proc.kill()
            signal.alarm(0)
            signal.signal(signal.SIGALRM, old)


SIZES = {101: "xEventGroupCreateStatic", 406: "xQueueGenericCreateStatic", 1285: "xTaskCreateStatic"}
GUARDS = {285: "MPU_SetIndexFreeInKernelObjectPool", 323: "MPU_StoreHandleAndDataAtIndex",
          335: "MPU_GetHandleAtIndex", 302: "MPU_GetIndexForHandle", 3369: "prvTaskIsTaskSuspended"}
RETURNS = {1609: "xTaskCreateStatic", 1830: "xTaskCreateRestrictedStatic",
           1831: "xTaskCreateRestrictedStatic", 2948: "xQueueGenericCreateStatic",
           4251: "xEventGroupCreateStatic", 3690: "xTaskCreateStatic",
           699: "xPortIsAuthorizedToAccessKernelObject"}
CASES = [*SIZES, *GUARDS, *RETURNS, 307]


def vendor_fault(cmd, case):
    with boot(cmd) as (cpu, output):
        cpu.stop("main")
        cpu.write(cpu.symbols["fault_case"], 0, case)
        if case in SIZES:
            # Corrupt the volatile size copy between its store and reload.
            code = cpu.code(SIZES[case])
            sites = [(pc, int(args.split("#")[1].split("]")[0]))
                     for (_, prev, dest), (pc, op, args) in zip(code, code[1:])
                     if prev == "str" and op == "ldr" and "[sp, #" in args
                     and dest.partition(",")[2] == args.partition(",")[2]]
            require(len(sites) == 1, sites)
            pc, offset = sites[0]
            cpu.stop(pc)
            addr = cpu.reg(13) + offset
            size = cpu.word(addr)
            require(size in (24, 72, 892), size)
            cpu.write(addr, size, size ^ 1)
        elif case in GUARDS:
            cpu.stop(GUARDS[case])
            if case in (302, 3369):
                require(cpu.reg(0) == cpu.word(cpu.symbols["pxCurrentTCB"]) != 0, case)
                cpu.change(0, cpu.reg(0), 0)
            else:
                cpu.change(0, 0, 4)
        elif case == 307:
            cpu.stop("MPU_GetIndexForHandle")
            addr = cpu.symbols["xKernelObjectPool"]
            require(cpu.word(addr) == cpu.reg(0) != 0, case)
            cpu.write(addr + 4, 2, 0)
        else:
            cpu.stop(RETURNS[case])
            ptr = cpu.reg(1)
            cpu.stop(cpu.reg(14) & ~1)
            if case == 1831:
                require(cpu.reg(0) == 1 and cpu.word(ptr) != 0, case)
                cpu.write(ptr, cpu.word(ptr), 0)
            else:
                value = cpu.reg(0)
                require(value == 1 if case in (699, 1830) else 0x20000000 <= value < 0x20010000, case)
                cpu.change(0, value, 0)
        if case in SIZES or case in GUARDS:
            cpu.stop("__wrap_osr_boot_test_fail")
            caller = cpu.reg(14) - 3
            require(any(pc + 2 == caller and op == "bl" and "__wrap_osr_boot_test_fail" in args
                        for pc, op, args in cpu.code((SIZES | GUARDS)[case])), case)
        cpu.stop("osr_vendor_pass")
    return cpu.log
