"""Conditional RV32/RVC slice execution, never ELF/SDK or device admission.

Inputs are explicitly declared code/data objects. Their consistency checks do
not authenticate an ELF image. Portable API summaries assume normal return,
callee-saved/SP preservation and no writes to caller frames or selected global
objects. Pad input is an independent0/1 observation, never the output latch.
Object alignment/write permissions are model premises, not physical MMU facts.
The native pinMode summary additionally assumes preservation of the modeled
GPIO latch/register state; this peripheral-effect premise does not follow from
ABI preservation and does not establish actual SDK pinMode behavior.
Native unrelated-bit proofs apply algebraically to arbitrary incoming latch
values for each observed command mask, not to all initial states taking the
same execution path.
Full ELF/SDK factories, actual native witnesses and delay qualification remain
separate work; no caller-supplied capture can obtain those claims here.
"""

from dataclasses import dataclass, field
from enum import Enum


_U32 = 0xFFFFFFFF
_STACK_TOP = 0x7FFF0000
_STACK_BOTTOM = _STACK_TOP - 0x10000
_SAVED = (8, 9, *range(18, 28))
_CALLER = (1, 5, 6, 7, *range(10, 18), *range(28, 32))
_UNKNOWN = object()


class ApiKind(Enum):
    WRITE = "digitalWrite"
    READ = "digitalRead"
    MODE = "pinMode"


class MemoryPolicy(Enum):
    DECLARED_OBJECTS = "declared-objects"


@dataclass(frozen=True, slots=True)
class CodeBlock:
    symbol: str
    address: int
    code: bytes


@dataclass(frozen=True, slots=True)
class DataBlock:
    symbol: str
    address: int
    size: int
    data: bytes | None
    writable: bool = True


@dataclass(frozen=True, slots=True)
class ApiBoundary:
    kind: ApiKind
    address: int
    symbol: str


@dataclass(frozen=True, slots=True)
class Program:
    code: tuple[CodeBlock, ...]
    data: tuple[DataBlock, ...]
    boundaries: tuple[ApiBoundary, ...]
    zero_initialized_bss: bool
    memory_policy: MemoryPolicy = MemoryPolicy.DECLARED_OBJECTS
    native_gpio: "NativeGpioMap | None" = None
    initial_out: int = 0
    pad_input: int = 0


@dataclass(frozen=True, slots=True)
class Event:
    name: str
    arguments: tuple[int, ...]


@dataclass(frozen=True, slots=True)
class ExecutionPath:
    events: tuple[Event, ...]
    pad_samples: tuple[int, ...]
    entered_symbols: tuple[str, ...]
    final_memory: dict[str, bytes | None]
    normal_return: bool = True
    stack_restored: bool = True
    callee_saved_restored: bool = True
    mmio_events: tuple = ()
    initial_out: int | None = None
    final_out: int | None = None


@dataclass(slots=True)
class SliceResult:
    authentication_errors: list[str] = field(default_factory=list)
    decode_errors: list[str] = field(default_factory=list)
    execution_errors: list[str] = field(default_factory=list)
    paths: list[ExecutionPath] = field(default_factory=list)
    failure_event_prefixes: list[tuple[Event, ...]] = field(default_factory=list)
    assumptions: tuple[str, ...] = ()
    scope: str = "conditional-rv32-slice-execution"
    factory_admission: bool = False
    runtime_proven: bool = False
    delay_qualified: bool = False
    native_mmio_qualified: bool = False


@dataclass(frozen=True, slots=True)
class PropertyAssessment:
    errors: list[str]
    factory_admission: bool = False
    runtime_proven: bool = False


@dataclass(frozen=True, slots=True)
class _SavedValue:
    register: int


@dataclass(frozen=True, slots=True)
class _ReturnToken:
    address: int | None
    serial: int


@dataclass(frozen=True, slots=True)
class _WordPart:
    value: object
    index: int


@dataclass(frozen=True, slots=True)
class _Frame:
    token: _ReturnToken
    sp: int
    saved: tuple[object, ...]
    block: CodeBlock


@dataclass(slots=True)
class _State:
    pc: int
    registers: list[object]
    memory: dict[int, object]
    frames: list[_Frame]
    events: list[Event] = field(default_factory=list)
    pad: list[int] = field(default_factory=list)
    entered: list[str] = field(default_factory=list)
    steps: int = 0
    serial: int = 1
    done: bool = False
    mmio: list["MmioEvent"] = field(default_factory=list)
    out: int | None = None
    initial_out: int | None = None
    active_pc: int = 0

    def fork(self):
        return _State(
            self.pc,
            list(self.registers),
            dict(self.memory),
            list(self.frames),
            list(self.events),
            list(self.pad),
            list(self.entered),
            self.steps,
            self.serial,
            self.done,
            mmio=list(self.mmio),
            out=self.out,
            initial_out=self.initial_out,
            active_pc=self.active_pc,
        )


class _DecodeFailure(Exception):
    pass


class _ExecutionFailure(Exception):
    pass


def _sext(value: int, bits: int) -> int:
    return (value ^ (1 << (bits - 1))) - (1 << (bits - 1))


def _integer(value: object, error: str = "unknown-scalar") -> int:
    if type(value) is not int:
        raise _ExecutionFailure(error)
    return value & _U32


def _put(state: _State, register: int, value: object) -> None:
    if register:
        state.registers[register] = value & _U32 if type(value) is int else value
    state.registers[0] = 0


def _add(left: object, right: object) -> object:
    # Exact moves through ADDI0/ADD x0 preserve opaque saved/return tokens.
    if type(right) is int and right == 0:
        return left
    if type(left) is int and left == 0:
        return right
    return (_integer(left) + _integer(right)) & _U32


def _overlap(start: int, size: int, other: int, other_size: int) -> bool:
    return start < other + other_size and other < start + size


@dataclass(slots=True)
class _Machine:
    program: Program
    starts: set[int] = field(default_factory=set)
    api: dict[int, ApiBoundary] = field(default_factory=dict)

    def validate(self) -> None:
        if (
            not isinstance(self.program.code, tuple)
            or not isinstance(self.program.data, tuple)
            or not isinstance(self.program.boundaries, tuple)
            or type(self.program.zero_initialized_bss) is not bool
        ):
            raise ValueError("invalid-program-declarations")
        if self.program.memory_policy is not MemoryPolicy.DECLARED_OBJECTS:
            raise ValueError("unknown-memory-policy")
        names = set()
        intervals = []
        for block in self.program.code:
            if (
                not isinstance(block, CodeBlock)
                or type(block.address) is not int
                or not isinstance(block.code, bytes)
                or not block.code
                or block.address & 1
                or len(block.code) & 1
            ):
                raise ValueError("invalid-code-object")
            self._interval(
                block.symbol, block.address, len(block.code), names, intervals
            )
            offset = 0
            while offset < len(block.code):
                self.starts.add(block.address + offset)
                half = int.from_bytes(block.code[offset : offset + 2], "little")
                width = 2 if half & 3 != 3 else 4
                if offset + width > len(block.code):
                    raise ValueError("truncated-instruction-width")
                offset += width
        for block in self.program.data:
            if (
                not isinstance(block, DataBlock)
                or type(block.size) is not int
                or block.size <= 0
                or type(block.address) is not int
                or type(block.writable) is not bool
                or block.data is not None
                and (not isinstance(block.data, bytes) or len(block.data) != block.size)
            ):
                raise ValueError("invalid-data-object")
            self._interval(block.symbol, block.address, block.size, names, intervals)
        if self.program.native_gpio is not None:
            derived = native_gpio_map(self.program)
            if (
                not isinstance(self.program.native_gpio, NativeGpioMap)
                or self.program.native_gpio != derived
            ):
                raise ValueError("unbound-native-register-map")
            if any(
                type(value) is not int or not 0 <= value <= _U32
                for value in (self.program.initial_out, self.program.pad_input)
            ):
                raise ValueError("invalid-native-latch-or-input-premise")
        expected = {
            "_ZN2fl12digitalWriteEiNS_8PinValueE": ApiKind.WRITE,
            "_ZN2fl11digitalReadEi": ApiKind.READ,
            "_ZN2fl7pinModeEiNS_7PinModeE": ApiKind.MODE,
        }
        for boundary in self.program.boundaries:
            if (
                not isinstance(boundary, ApiBoundary)
                or expected.get(boundary.symbol) is not boundary.kind
                or boundary.address in self.api
                or not any(
                    block.symbol == boundary.symbol
                    and block.address == boundary.address
                    for block in self.program.code
                )
            ):
                raise ValueError("unbound-api-entry")
            self.api[boundary.address] = boundary

    @staticmethod
    def _interval(symbol, start, size, names, intervals):
        if (
            not isinstance(symbol, str)
            or not symbol
            or symbol in names
            or start < 0
            or start + size > 1 << 32
            or _overlap(start, size, _STACK_BOTTOM, _STACK_TOP - _STACK_BOTTOM)
        ):
            raise ValueError("invalid-object-identity-or-range")
        if any(_overlap(start, size, address, length) for address, length in intervals):
            raise ValueError("overlapping-declared-objects")
        names.add(symbol)
        intervals.append((start, size))

    def block(self, pc):
        matches = [
            block
            for block in self.program.code
            if block.address <= pc < block.address + len(block.code)
        ]
        if len(matches) != 1:
            raise _ExecutionFailure("unbound-instruction-address")
        if pc not in self.starts:
            raise _ExecutionFailure("interior-instruction-target")
        return matches[0]

    def entry(self, pc):
        block = self.block(pc)
        if pc != block.address:
            raise _ExecutionFailure("interior-call-target")
        return block

    def memory_owner(self, state, address, width, write):
        operation = "store" if write else "load"
        if address % width:
            raise _ExecutionFailure("misaligned-" + operation)
        if not 0 <= address <= (1 << 32) - width:
            raise _ExecutionFailure("invalid-memory-range")
        for block in self.program.code:
            if block.address <= address and address + width <= block.address + len(
                block.code
            ):
                if write:
                    raise _ExecutionFailure("readonly-store")
                return block
        for block in self.program.data:
            if (
                block.address <= address
                and address + width <= block.address + block.size
            ):
                if write and not block.writable:
                    raise _ExecutionFailure("readonly-store")
                return block
        if (
            state.frames
            and _integer(state.registers[2]) <= address
            and address + width <= state.frames[-1].sp
        ):
            if _STACK_BOTTOM <= address and address + width <= _STACK_TOP:
                return None
        if any(
            _overlap(address, width, block.address, block.size)
            for block in self.program.data
        ):
            raise _ExecutionFailure("cross-object-" + operation)
        raise _ExecutionFailure("unknown-" + operation)

    def load(self, state, address, width, signed=False):
        register = self.native_register(address, width, False)
        if register is not None:
            if register not in ("OUT", "IN"):
                raise _ExecutionFailure("writeonly-load")
            value = state.out if register == "OUT" else self.program.pad_input
            state.mmio.append(
                MmioEvent(
                    "read",
                    register,
                    address,
                    value,
                    width,
                    state.out,
                    state.out,
                    0,
                    state.active_pc,
                )
            )
            return value
        owner = self.memory_owner(state, address, width, False)
        if isinstance(owner, CodeBlock):
            offset = address - owner.address
            value = int.from_bytes(owner.code[offset : offset + width], "little")
        else:
            parts = [
                state.memory.get(address + index, _UNKNOWN) for index in range(width)
            ]
            if width == 4 and all(
                isinstance(part, _WordPart)
                and part.index == index
                and part.value == parts[0].value
                for index, part in enumerate(parts)
            ):
                return parts[0].value
            if not all(type(part) is int for part in parts):
                raise _ExecutionFailure("unknown-load")
            value = int.from_bytes(bytes(parts), "little")
        return _sext(value, width * 8) & _U32 if signed else value

    def store(self, state, address, width, value):
        register = self.native_register(address, width, True)
        if register is not None:
            if register == "IN":
                raise _ExecutionFailure("readonly-store")
            value = _integer(value, "unknown-store-value")
            before = state.out
            if register == "SET":
                after, affected = before | value, value
            elif register == "CLEAR":
                after, affected = before & ~value & _U32, value
            else:
                after, affected = value, _U32
            state.mmio.append(
                MmioEvent(
                    "write",
                    register,
                    address,
                    value,
                    width,
                    before,
                    after,
                    affected,
                    state.active_pc,
                )
            )
            state.out = after
            return
        owner = self.memory_owner(state, address, width, True)
        if type(value) is int:
            parts = list((value & ((1 << (width * 8)) - 1)).to_bytes(width, "little"))
        elif (
            owner is None
            and width == 4
            and isinstance(value, (_ReturnToken, _SavedValue))
        ):
            parts = [_WordPart(value, index) for index in range(4)]
        else:
            raise _ExecutionFailure("unknown-store-value")
        for index, part in enumerate(parts):
            state.memory[address + index] = part

    def native_register(self, address, width, write):
        gpio = self.program.native_gpio
        if gpio is None:
            return None
        for name, base in (
            ("OUT", gpio.out),
            ("IN", gpio.input),
            ("SET", gpio.set),
            ("CLEAR", gpio.clear),
        ):
            if _overlap(address, width, base, 4):
                if address % width:
                    raise _ExecutionFailure(
                        "misaligned-store" if write else "misaligned-load"
                    )
                if width != 4 or address != base:
                    raise _ExecutionFailure("mmio-width")
                return name
        return None

    @staticmethod
    def check_frame(state):
        if not state.frames:
            raise _ExecutionFailure("missing-call-frame")
        frame = state.frames[-1]
        if state.registers[2] != frame.sp:
            raise _ExecutionFailure("stack-not-restored")
        if tuple(state.registers[index] for index in _SAVED) != frame.saved:
            raise _ExecutionFailure("callee-saved-not-restored")

    def returned(self, state, token):
        if (
            not isinstance(token, _ReturnToken)
            or not state.frames
            or token != state.frames[-1].token
        ):
            raise _ExecutionFailure("unproven-return-token")
        self.check_frame(state)
        state.frames.pop()
        if token.address is None:
            state.done = True
        else:
            self.block(token.address)
            state.pc = token.address

    def api_return(self, state, boundary, token, tail):
        count = 1 if boundary.kind is ApiKind.READ else 2
        arguments = tuple(
            _sext(_integer(state.registers[index], "unknown-api-argument"), 32)
            for index in range(10, 10 + count)
        )
        state.entered.append(boundary.symbol)
        state.events.append(Event(boundary.kind.value, arguments))
        results = [state, state.fork()] if boundary.kind is ApiKind.READ else [state]
        for index, branch in enumerate(results):
            if tail:
                self.returned(branch, token)
            else:
                branch.pc = token.address
            for register in _CALLER:
                _put(branch, register, _UNKNOWN)
            if boundary.kind is ApiKind.READ:
                branch.pad.append(index)
                _put(branch, 10, index)
        return results

    @staticmethod
    def call_alignment(state):
        # A C-ABI precondition at entry, not an emulated physical fault. Check
        # before emitting a summary event or letting an ordinary callee repair
        # its stack. Local jumps/backedges do not create another ABI entry.
        if _integer(state.registers[2], "unknown-call-stack") & 15:
            raise _ExecutionFailure("misaligned-call-stack")

    def jump(self, state, target, rd, next_pc):
        if rd not in (0, 1):
            raise _DecodeFailure("unsupported-link-register")
        if target not in self.starts:
            raise _ExecutionFailure("interior-or-unbound-control-target")
        if (
            rd == 1
            or target in self.api
            or self.block(target) is not state.frames[-1].block
        ):
            self.call_alignment(state)
        if target in self.api:
            if rd == 1:
                state.serial += 1
                token = _ReturnToken(next_pc, state.serial)
                _put(state, 1, token)
            else:
                token = state.registers[1]
            return self.api_return(state, self.api[target], token, rd == 0)
        target_block = self.block(target)
        if rd == 1:
            self.entry(target)
            state.serial += 1
            token = _ReturnToken(next_pc, state.serial)
            _put(state, 1, token)
            state.frames.append(
                _Frame(
                    token,
                    _integer(state.registers[2]),
                    tuple(state.registers[index] for index in _SAVED),
                    target_block,
                )
            )
            state.entered.append(target_block.symbol)
        elif target_block is not state.frames[-1].block:
            self.entry(target)
            self.check_frame(state)
            old = state.frames[-1]
            state.frames[-1] = _Frame(old.token, old.sp, old.saved, target_block)
            state.entered.append(target_block.symbol)
        state.pc = target
        return [state]

    def indirect(self, state, rs_value, immediate, rd, next_pc):
        if isinstance(rs_value, _ReturnToken):
            if immediate or rd:
                raise _ExecutionFailure("altered-return-token")
            self.returned(state, rs_value)
            return [state]
        target = (_integer(rs_value, "unknown-indirect-target") + immediate) & _U32 & ~1
        return self.jump(state, target, rd, next_pc)

    def branch(self, state, target, condition):
        if condition:
            block = self.block(target)
            if block is not state.frames[-1].block:
                raise _ExecutionFailure("cross-function-conditional-branch")
            state.pc = target
        return [state]

    def step(self, state):
        state.active_pc = state.pc
        block = self.block(state.pc)
        offset = state.pc - block.address
        half = int.from_bytes(block.code[offset : offset + 2], "little")
        if half & 3 != 3:
            return self.compressed(state, half)
        if half & 0x1F == 0x1F:
            raise _DecodeFailure("unsupported-instruction-width")
        word = int.from_bytes(block.code[offset : offset + 4], "little")
        return self.standard(state, word)

    def standard(self, state, word):
        pc = state.pc
        state.pc += 4
        opcode = word & 0x7F
        rd, rs1, rs2 = (word >> 7) & 31, (word >> 15) & 31, (word >> 20) & 31
        f3, f7 = (word >> 12) & 7, word >> 25
        left, right = state.registers[rs1], state.registers[rs2]
        immediate = _sext(word >> 20, 12)
        if opcode == 0x37:
            _put(state, rd, word & 0xFFFFF000)
        elif opcode == 0x17:
            _put(state, rd, pc + (word & 0xFFFFF000))
        elif opcode == 0x13:
            if f3 == 0:
                value = _add(left, immediate)
            else:
                value = _integer(left)
                if f3 == 2:
                    value = int(_sext(value, 32) < immediate)
                elif f3 == 3:
                    value = int(value < (immediate & _U32))
                elif f3 == 4:
                    value ^= immediate & _U32
                elif f3 == 6:
                    value |= immediate & _U32
                elif f3 == 7:
                    value &= immediate & _U32
                elif f3 == 1 and f7 == 0:
                    value <<= rs2
                elif f3 == 5 and f7 in (0, 0x20):
                    value = (_sext(value, 32) if f7 else value) >> rs2
                else:
                    raise _DecodeFailure("unsupported-op-immediate")
            _put(state, rd, value)
        elif opcode == 0x33:
            if f3 == 0 and f7 == 0:
                value = _add(left, right)
            else:
                a, b = _integer(left), _integer(right)
                if f7 == 0x20 and f3 == 0:
                    value = a - b
                elif f7 == 0x20 and f3 == 5:
                    value = _sext(a, 32) >> (b & 31)
                elif f7 != 0:
                    raise _DecodeFailure("unsupported-register-operation")
                elif f3 == 1:
                    value = a << (b & 31)
                elif f3 == 2:
                    value = int(_sext(a, 32) < _sext(b, 32))
                elif f3 == 3:
                    value = int(a < b)
                elif f3 == 4:
                    value = a ^ b
                elif f3 == 5:
                    value = a >> (b & 31)
                elif f3 == 6:
                    value = a | b
                elif f3 == 7:
                    value = a & b
                else:
                    raise _DecodeFailure("unsupported-register-operation")
            _put(state, rd, value)
        elif opcode == 0x03:
            widths = {0: 1, 1: 2, 2: 4, 4: 1, 5: 2}
            if f3 not in widths:
                raise _DecodeFailure("unsupported-load")
            address = (_integer(left, "unknown-load-address") + immediate) & _U32
            _put(state, rd, self.load(state, address, widths[f3], f3 in (0, 1)))
        elif opcode == 0x23:
            widths = {0: 1, 1: 2, 2: 4}
            if f3 not in widths:
                raise _DecodeFailure("unsupported-store")
            immediate = _sext(((word >> 25) << 5) | ((word >> 7) & 31), 12)
            address = (_integer(left, "unknown-store-address") + immediate) & _U32
            self.store(state, address, widths[f3], right)
        elif opcode == 0x63:
            if f3 not in (0, 1, 4, 5, 6, 7):
                raise _DecodeFailure("unsupported-branch")
            a, b = _integer(left, "unknown-branch"), _integer(right, "unknown-branch")
            conditions = {
                0: a == b,
                1: a != b,
                4: _sext(a, 32) < _sext(b, 32),
                5: _sext(a, 32) >= _sext(b, 32),
                6: a < b,
                7: a >= b,
            }
            immediate = _sext(
                ((word >> 31) << 12)
                | (((word >> 7) & 1) << 11)
                | (((word >> 25) & 63) << 5)
                | (((word >> 8) & 15) << 1),
                13,
            )
            return self.branch(state, (pc + immediate) & _U32, conditions[f3])
        elif opcode == 0x6F:
            immediate = _sext(
                ((word >> 31) << 20)
                | (((word >> 12) & 255) << 12)
                | (((word >> 20) & 1) << 11)
                | (((word >> 21) & 1023) << 1),
                21,
            )
            return self.jump(state, (pc + immediate) & _U32, rd, state.pc)
        elif opcode == 0x67 and f3 == 0:
            return self.indirect(state, left, immediate, rd, state.pc)
        elif opcode == 0x0F and f3 == 0:
            if rd or rs1 or word >> 28:
                raise _DecodeFailure("unsupported-fence-form")
            if self.program.native_gpio is not None:
                state.mmio.append(
                    MmioEvent(
                        "fence",
                        None,
                        None,
                        None,
                        0,
                        state.out,
                        state.out,
                        0,
                        pc,
                        pred=(word >> 24) & 15,
                        succ=(word >> 20) & 15,
                    )
                )
        elif opcode == 0x73 and word in (0x00100073, 0x00000073):
            raise _ExecutionFailure("trap")
        else:
            raise _DecodeFailure("unsupported-rv32-opcode")
        return [state]

    def compressed(self, state, word):
        pc = state.pc
        state.pc += 2
        quadrant, f3 = word & 3, word >> 13
        rd, rs2 = (word >> 7) & 31, (word >> 2) & 31
        rp, dp = 8 + ((word >> 7) & 7), 8 + ((word >> 2) & 7)
        immediate = _sext(((word >> 12) & 1) << 5 | ((word >> 2) & 31), 6)
        if quadrant == 0:
            if f3 == 0:
                offset = (
                    ((word >> 7) & 15) << 6
                    | ((word >> 11) & 3) << 4
                    | ((word >> 5) & 1) << 3
                    | ((word >> 6) & 1) << 2
                )
                if not offset:
                    raise _DecodeFailure("reserved-addi4spn")
                _put(state, dp, _add(state.registers[2], offset))
            elif f3 in (2, 6):
                offset = (
                    ((word >> 5) & 1) << 6
                    | ((word >> 10) & 7) << 3
                    | ((word >> 6) & 1) << 2
                )
                address = (_integer(state.registers[rp]) + offset) & _U32
                if f3 == 2:
                    _put(state, dp, self.load(state, address, 4))
                else:
                    self.store(state, address, 4, state.registers[dp])
            else:
                raise _DecodeFailure("unsupported-rvc-q0")
        elif quadrant == 1:
            if f3 == 0:
                _put(state, rd, _add(state.registers[rd], immediate))
            elif f3 == 2:
                _put(state, rd, immediate)
            elif f3 == 3:
                if rd == 2:
                    offset = (
                        ((word >> 12) & 1) << 9
                        | ((word >> 6) & 1) << 4
                        | ((word >> 5) & 1) << 6
                        | ((word >> 3) & 3) << 7
                        | ((word >> 2) & 1) << 5
                    )
                    if not offset:
                        raise _DecodeFailure("reserved-addi16sp")
                    _put(state, 2, _add(state.registers[2], _sext(offset, 10)))
                elif rd and immediate:
                    _put(state, rd, immediate << 12)
                else:
                    raise _DecodeFailure("reserved-c-lui")
            elif f3 in (1, 5):
                offset = (
                    ((word >> 12) & 1) << 11
                    | ((word >> 11) & 1) << 4
                    | ((word >> 9) & 3) << 8
                    | ((word >> 8) & 1) << 10
                    | ((word >> 7) & 1) << 6
                    | ((word >> 6) & 1) << 7
                    | ((word >> 3) & 7) << 1
                    | ((word >> 2) & 1) << 5
                )
                return self.jump(
                    state,
                    (pc + _sext(offset, 12)) & _U32,
                    1 if f3 == 1 else 0,
                    state.pc,
                )
            elif f3 in (6, 7):
                offset = (
                    ((word >> 12) & 1) << 8
                    | ((word >> 10) & 3) << 3
                    | ((word >> 5) & 3) << 6
                    | ((word >> 3) & 3) << 1
                    | ((word >> 2) & 1) << 5
                )
                value = _integer(state.registers[rp], "unknown-branch")
                return self.branch(
                    state,
                    (pc + _sext(offset, 9)) & _U32,
                    (value == 0) if f3 == 6 else (value != 0),
                )
            elif f3 == 4:
                selector = (word >> 10) & 3
                if selector in (0, 1):
                    if word & 0x1000:
                        raise _DecodeFailure("rv32-shift-width")
                    value = _integer(state.registers[rp])
                    _put(state, rp, (_sext(value, 32) if selector else value) >> rs2)
                elif selector == 2:
                    _put(state, rp, _integer(state.registers[rp]) & (immediate & _U32))
                else:
                    if word & 0x1000:
                        raise _DecodeFailure("rv64-register-operation")
                    a, b = _integer(state.registers[rp]), _integer(state.registers[dp])
                    operation = (word >> 5) & 3
                    _put(state, rp, (a - b, a ^ b, a | b, a & b)[operation])
            else:
                raise _DecodeFailure("unsupported-rvc-q1")
        elif quadrant == 2:
            if f3 == 0:
                if word & 0x1000:
                    raise _DecodeFailure("rv32-shift-width")
                _put(state, rd, _integer(state.registers[rd]) << rs2)
            elif f3 == 2:
                if not rd:
                    raise _DecodeFailure("reserved-lwsp")
                offset = (
                    ((word >> 2) & 3) << 6
                    | ((word >> 12) & 1) << 5
                    | ((word >> 4) & 7) << 2
                )
                _put(
                    state,
                    rd,
                    self.load(state, (_integer(state.registers[2]) + offset) & _U32, 4),
                )
            elif f3 == 6:
                offset = ((word >> 7) & 3) << 6 | ((word >> 9) & 15) << 2
                self.store(
                    state,
                    (_integer(state.registers[2]) + offset) & _U32,
                    4,
                    state.registers[rs2],
                )
            elif f3 == 4:
                high = bool(word & 0x1000)
                if not rs2:
                    if not rd:
                        if high:
                            raise _ExecutionFailure("trap")
                        raise _DecodeFailure("reserved-jr")
                    return self.indirect(
                        state, state.registers[rd], 0, int(high), state.pc
                    )
                _put(
                    state,
                    rd,
                    _add(state.registers[rd], state.registers[rs2])
                    if high
                    else state.registers[rs2],
                )
            else:
                raise _DecodeFailure("unsupported-rvc-q2")
        else:
            raise _DecodeFailure("invalid-compressed-quadrant")
        return [state]

    def completed_path(self, state):
        final = {}
        for block in self.program.data:
            values = [
                state.memory.get(block.address + index, _UNKNOWN)
                for index in range(block.size)
            ]
            final[block.symbol] = (
                bytes(values) if all(type(value) is int for value in values) else None
            )
        return ExecutionPath(
            tuple(state.events),
            tuple(state.pad),
            tuple(state.entered),
            final,
            mmio_events=tuple(state.mmio),
            initial_out=state.initial_out,
            final_out=state.out,
        )


def execute_slice(
    program: Program,
    entry: int,
    *,
    argument: int | None = None,
    step_limit: int = 100000,
) -> SliceResult:
    result = SliceResult(
        assumptions=(
            "normal-callee-ABI-and-nonalias",
            "declared-object-memory-permissions",
            "entry-return-token-and-isolated-stack",
        )
    )
    if (
        not isinstance(program, Program)
        or type(step_limit) is not int
        or step_limit <= 0
    ):
        result.authentication_errors.append("invalid-conditional-program")
        return result
    if program.zero_initialized_bss:
        result.assumptions += ("selected-BSS-zero-initialization",)
    machine = _Machine(program)
    try:
        machine.validate()
        block = machine.entry(entry)
    except (ValueError, _ExecutionFailure) as error:
        result.authentication_errors.append(str(error))
        return result
    registers = [_UNKNOWN] * 32
    registers[0], registers[2] = 0, _STACK_TOP
    token = _ReturnToken(None, 0)
    registers[1] = token
    for index in _SAVED:
        registers[index] = _SavedValue(index)
    if argument is not None:
        if type(argument) is not int or not 0 <= argument <= _U32:
            result.execution_errors.append("invalid-entry-argument")
            return result
        registers[10] = argument
    memory = {}
    for item in program.data:
        values = item.data
        if values is None and program.zero_initialized_bss:
            values = bytes(item.size)
        if values is not None:
            memory.update(
                {item.address + index: value for index, value in enumerate(values)}
            )
    state = _State(
        entry,
        registers,
        memory,
        [_Frame(token, _STACK_TOP, tuple(registers[index] for index in _SAVED), block)],
        entered=[block.symbol],
    )
    if program.native_gpio is not None:
        state.out = program.initial_out
        state.initial_out = program.initial_out
        result.assumptions += (
            "declared-native-register-effects",
            "native-pinMode-summary-no-latch-writes",
        )
    pending = [state]
    total_steps = 0
    while pending:
        state = pending.pop()
        try:
            while not state.done:
                if state.steps >= step_limit or total_steps >= step_limit:
                    raise _ExecutionFailure("step-limit")
                state.steps += 1
                total_steps += 1
                successors = machine.step(state)
                if len(pending) + len(successors) > 256:
                    raise _ExecutionFailure("path-limit")
                if len(successors) > 1:
                    pending.extend(successors[1:])
                state = successors[0]
            result.paths.append(machine.completed_path(state))
        except _DecodeFailure as error:
            result.failure_event_prefixes.append(tuple(state.events))
            if str(error) not in result.decode_errors:
                result.decode_errors.append(str(error))
        except _ExecutionFailure as error:
            result.failure_event_prefixes.append(tuple(state.events))
            if str(error) not in result.execution_errors:
                result.execution_errors.append(str(error))
    # No successful subset may conceal an unresolved/error path.
    if result.authentication_errors or result.decode_errors or result.execution_errors:
        result.paths.clear()
    return result


def _complete(result: SliceResult) -> bool:
    return (
        bool(result.paths)
        and all(
            path.normal_return and path.stack_restored and path.callee_saved_restored
            for path in result.paths
        )
        and not (
            result.authentication_errors
            or result.decode_errors
            or result.execution_errors
        )
    )


def assess_portable_bit(result: SliceResult, value: int) -> PropertyAssessment:
    errors = []
    if not _complete(result):
        return PropertyAssessment(["incomplete-execution"])
    for path in result.paths:
        events = [(event.name, event.arguments) for event in path.events]
        if (
            not events
            or events[0][0] != "digitalWrite"
            or len(events) < 3
            and not any(item == ("digitalWrite", (2, value & 1)) for item in events)
        ):
            error = "portable-route-missing"
        elif events[0][1][0] != 2:
            error = "data-pin-mismatch"
        elif events[0][1][1] != value & 1:
            error = "data-value-mismatch"
        elif events[1:] != [("digitalWrite", (3, 1)), ("digitalWrite", (3, 0))]:
            error = "clock-phase-missing"
        else:
            continue
        if error not in errors:
            errors.append(error)
    return PropertyAssessment(errors)


def assess_portable_byte(result: SliceResult, value: int) -> PropertyAssessment:
    errors = []
    if not _complete(result):
        return PropertyAssessment(["incomplete-execution"])
    for path in result.paths:
        events = [(event.name, event.arguments) for event in path.events]
        if len(events) != 24:
            error = "byte-event-count"
        elif any(
            events[index * 3][0] != "digitalWrite" or events[index * 3][1][0] != 2
            for index in range(8)
        ):
            error = "portable-route-missing"
        elif [events[index * 3][1][1] for index in range(8)] != [
            (value >> bit) & 1 for bit in range(7, -1, -1)
        ]:
            error = "byte-data-order-mismatch"
        elif any(
            events[index * 3 + 1 : index * 3 + 3]
            != [("digitalWrite", (3, 1)), ("digitalWrite", (3, 0))]
            for index in range(8)
        ):
            error = "clock-phase-missing"
        else:
            continue
        if error not in errors:
            errors.append(error)
    return PropertyAssessment(errors)


@dataclass(frozen=True, slots=True)
class NativeGpioMap:
    out: int
    input: int
    set: int
    clear: int
    factory_admission: bool = False


@dataclass(frozen=True, slots=True)
class MmioEvent:
    kind: str
    register: str | None
    address: int | None
    value: int | None
    width: int
    before_out: int
    after_out: int
    affected_mask: int
    pc: int
    pred: int = 0
    succ: int = 0


@dataclass(frozen=True, slots=True)
class NativeAssessment:
    """Per-observed-command-mask algebra, not universal path invariance.

    An unaffected bit is preserved for any incoming latch value by each
    observed command's declared transfer function. This does not prove that
    other initial latch values execute the same path or command sequence.
    """

    errors: list[str]
    unrelated_bits_proven: bool
    preserved_mask: int
    proof_method: str = "per-event-symbolic-mask"
    factory_admission: bool = False
    runtime_proven: bool = False


def native_gpio_map(program: Program) -> NativeGpioMap:
    """Bind declared IO words to caller-capture exports, not to an ELF/SDK.

    Export ownership, initializer bytes and read-only object permissions are
    model declarations. Physical register semantics and image authenticity are
    not established by these caller-provided objects.
    """
    if not isinstance(program, Program):
        raise ValueError("invalid-export-program")
    values = {}
    export_names = (
        "merge_sdk_out",
        "merge_sdk_input",
        "merge_sdk_set",
        "merge_sdk_clear",
    )
    for name in export_names:
        matches = [block for block in program.data if block.symbol == name]
        if len(matches) != 1:
            raise ValueError("missing-or-ambiguous-export-symbol")
        block = matches[0]
        if (
            type(block.size) is not int
            or block.size != 4
            or not isinstance(block.data, bytes)
            or len(block.data) != 4
        ):
            raise ValueError("invalid-export-word-bytes")
        if block.writable is not False:
            raise ValueError("export-must-be-readonly")
        if (
            type(block.address) is not int
            or block.address < 0
            or block.address & 3
            or block.address + 4 > 1 << 32
        ):
            raise ValueError("invalid-export-word-address")
        # The export object itself must have one complete declared owner.
        if any(
            other is not block and _overlap(block.address, 4, other.address, other.size)
            for other in program.data
        ):
            raise ValueError("export-object-alias")
        if any(
            _overlap(block.address, 4, other.address, len(other.code))
            for other in program.code
        ):
            raise ValueError("export-code-alias")
        values[name] = int.from_bytes(block.data, "little")
    addresses = list(values.values())
    for index, address in enumerate(addresses):
        if address == 0 or address + 4 > 1 << 32:
            raise ValueError("invalid-native-register-address-range")
        if address & 3:
            raise ValueError("unaligned-native-register-address")
        if any(_overlap(address, 4, other, 4) for other in addresses[index + 1 :]):
            raise ValueError("native-registers-must-be-distinct-no-alias")
        if _overlap(address, 4, _STACK_BOTTOM, _STACK_TOP - _STACK_BOTTOM):
            raise ValueError("native-register-stack-alias")
        if any(
            _overlap(address, 4, block.address, len(block.code))
            for block in program.code
        ):
            raise ValueError("native-register-code-alias")
        if any(
            _overlap(address, 4, block.address, block.size) for block in program.data
        ):
            raise ValueError("native-register-data-alias")
    return NativeGpioMap(*(values[name] for name in export_names))


def _native_effects(result: SliceResult, allowed_mask: int) -> NativeAssessment:
    if not _complete(result) or any(
        path.initial_out is None or path.final_out is None for path in result.paths
    ):
        return NativeAssessment(["incomplete-native-execution"], False, 0)
    affected = 0
    errors = []
    for path in result.paths:
        for event in path.mmio_events:
            if event.kind != "write":
                continue
            value = event.value
            if type(value) is not int or event.width != 4:
                errors.append("invalid-register-effect")
                continue
            if event.register == "SET":
                expected = event.before_out | value
                footprint = value
            elif event.register == "CLEAR":
                expected = event.before_out & ~value & _U32
                footprint = value
            elif event.register == "OUT":
                expected, footprint = value, _U32
            else:
                errors.append("invalid-register-effect")
                continue
            if event.after_out != expected or event.affected_mask != footprint:
                errors.append("invalid-register-effect")
            affected |= footprint
    preserved = _U32 ^ affected
    # This is a per-command algebraic fact for ANY incoming latch word. It is
    # deliberately not inferred from before^after for a sampled initial word.
    return NativeAssessment(
        list(dict.fromkeys(errors)),
        not errors and not (affected & ~allowed_mask & _U32),
        preserved,
    )


def _io_output_fences(events: tuple[MmioEvent, ...], store: MmioEvent) -> bool:
    try:
        index = next(index for index, event in enumerate(events) if event is store)
    except StopIteration:
        return False
    if not 0 < index < len(events) - 1:
        return False
    before, after = events[index - 1], events[index + 1]
    # RISC-V FENCE I/O domains are distinct from ordinary memory R/W. Device
    # Output is bit2 in BOTH pred/succ (unprivileged ISA RV32I FENCE chapter).
    # Two unrelated fences elsewhere do not bracket this relevant data store.
    return all(
        event.kind == "fence" and event.pred & 4 and event.succ & 4
        for event in (before, after)
    )


def _native_phase_errors(
    path: ExecutionPath, writes: list[MmioEvent], value: int
) -> list[str]:
    errors = []
    if len(writes) != 3:
        return ["clock-phase-missing"]
    data, high, low = writes
    if data.register == "OUT":
        errors.append("non-atomic-output-store")
    if data.value != 4 or data.width != 4:
        errors.append("data-mask-mismatch")
    if data.register != ("SET" if value & 1 else "CLEAR"):
        errors.append("data-value-mismatch")
    if (high.register, high.value, high.width) != ("SET", 8, 4) or (
        low.register,
        low.value,
        low.width,
    ) != ("CLEAR", 8, 4):
        errors.append("clock-phase-missing")
    if not _io_output_fences(path.mmio_events, data):
        errors.append("missing-io-output-fence")
    return errors


def assess_native_bit(result: SliceResult, value: int) -> NativeAssessment:
    effect = _native_effects(result, 4 | 8)
    if not _complete(result):
        return effect
    errors = list(effect.errors)
    for path in result.paths:
        if path.initial_out is None or path.initial_out & 8:
            errors.append("initial-clock-not-low")
        if path.events:
            errors.append("native-route-missing")
        writes = [event for event in path.mmio_events if event.kind == "write"]
        errors.extend(_native_phase_errors(path, writes, value))
    return NativeAssessment(
        list(dict.fromkeys(errors)), effect.unrelated_bits_proven, effect.preserved_mask
    )


def assess_native_byte(result: SliceResult, value: int) -> NativeAssessment:
    effect = _native_effects(result, 4 | 8)
    if not _complete(result):
        return effect
    errors = list(effect.errors)
    for path in result.paths:
        if path.initial_out is None or path.initial_out & 8:
            errors.append("initial-clock-not-low")
        if path.events:
            errors.append("native-route-missing")
        writes = [event for event in path.mmio_events if event.kind == "write"]
        if len(writes) != 24:
            errors.append("byte-event-count")
            continue
        for index in range(8):
            phase = _native_phase_errors(
                path, writes[index * 3 : index * 3 + 3], (value >> (7 - index)) & 1
            )
            errors.extend(
                "byte-data-order-mismatch" if error == "data-value-mismatch" else error
                for error in phase
            )
    return NativeAssessment(
        list(dict.fromkeys(errors)), effect.unrelated_bits_proven, effect.preserved_mask
    )


def assess_native_toggle(result: SliceResult) -> NativeAssessment:
    effect = _native_effects(result, 4)
    if not _complete(result):
        return effect
    errors = list(effect.errors)
    for path in result.paths:
        reads = [event for event in path.mmio_events if event.kind == "read"]
        writes = [event for event in path.mmio_events if event.kind == "write"]
        if len(reads) != 1 or reads[0].register != "OUT":
            errors.append("toggle-latch-source")
        if len(writes) != 1 or path.initial_out is None:
            errors.append("toggle-effect-mismatch")
            continue
        expected = "CLEAR" if path.initial_out & 4 else "SET"
        if (writes[0].register, writes[0].value, writes[0].width) != (
            expected,
            4,
            4,
        ) or path.final_out != path.initial_out ^ 4:
            errors.append("toggle-effect-mismatch")
    return NativeAssessment(
        list(dict.fromkeys(errors)), effect.unrelated_bits_proven, effect.preserved_mask
    )
