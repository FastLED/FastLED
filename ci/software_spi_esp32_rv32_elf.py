"""Strict structural ELF objects for a future owned RV32 build factory.

This parser binds bytes to ELF declarations, not to a compiler, SDK installation,
source snapshot, runtime image, or device. NOBITS is returned without invented
initial bytes. SDK NOLOAD reservation geometry uses the separately reviewed
pinned linker-script exception; it does not qualify BIN mapping or startup.
"""

import hashlib
import struct
from dataclasses import dataclass
from pathlib import Path

from ci.software_spi_esp32_c6_mode_proof import _LAYOUT_HASHES, _sdk_reservation


_LIMIT = 1 << 32
_RESERVED = 0xFF00


@dataclass(frozen=True)
class ElfObject:
    raw_name: str
    address: int
    size: int
    section_index: int
    binding: int
    kind: int
    data: bytes | None


@dataclass(frozen=True)
class ElfObjects:
    objects: dict[str, ElfObject]
    elf_sha256: str
    scope: str = "structurally-bound-elf-objects"
    factory_admission: bool = False
    sdk_authenticated: bool = False
    startup_zeroing_proven: bool = False


def _extent(start: int, size: int, limit: int = _LIMIT) -> tuple[int, int]:
    if start < 0 or size < 0 or start >= limit or size > limit - start:
        raise ValueError("ELF interval overflow/outside storage")
    return start, start + size


def _overlap(a: tuple[int, int], b: tuple[int, int]) -> bool:
    return a[0] < b[1] and b[0] < a[1]


def _power(value: int) -> bool:
    return value in (0, 1) or value & (value - 1) == 0


def _string(table: bytes, offset: int) -> str:
    if offset >= len(table):
        raise ValueError("ELF string offset outside table")
    end = table.find(b"\0", offset)
    if end < 0:
        raise ValueError("unterminated ELF string")
    try:
        return table[offset:end].decode("ascii")
    except UnicodeDecodeError as error:
        raise ValueError("non-ASCII ELF identity") from error


def _iram_padding(image, sections, programs, names, directory):
    """Qualify one pinned SDK alignment pad, not generic ELF NOBITS validity.

    File padding is checked independently of the section's absent payload.
    Neither this supported-layout restriction nor zeros in the LOAD prove BSS
    startup initialization or runtime memory mapping.
    """
    named = {}
    for index, row in enumerate(sections):
        named.setdefault(_string(names, row[0]), []).append(index)
    if ".iram0.text_end" not in named:
        return None
    if len(named[".iram0.text_end"]) != 1 or len(named.get(".iram0.text", [])) != 1:
        raise ValueError("ambiguous SDK IRAM padding identity")
    for filename, expected in _LAYOUT_HASHES.items():
        path = directory / filename
        if (
            path.is_symlink()
            or hashlib.sha256(path.read_bytes()).hexdigest() != expected
        ):
            raise ValueError("unbound SDK IRAM alignment script")
    text = sections[named[".iram0.text"][0]]
    index = named[".iram0.text_end"][0]
    pad = sections[index]
    start = text[3] + text[5]
    end = (start + 3) & ~3
    if (
        (text[1], text[2]) != (1, 6)
        or not text[5]
        or text[3] % 256
        or (pad[1], pad[2], pad[3], pad[4], pad[5], pad[8])
        != (8, 3, start, text[4] + text[5], end - start, 1)
    ):
        raise ValueError("unqualified SDK IRAM padding geometry")
    owners = [
        row
        for row in programs
        if row[0] == 1 and _overlap((text[3], end), _extent(row[2], row[5]))
    ]
    if len(owners) != 1:
        raise ValueError("ambiguous SDK IRAM padding LOAD")
    load = owners[0]
    if (
        load[6] != 7
        or load[2] != load[3]
        or not load[2] <= text[3] <= end <= load[2] + load[4]
        or text[4] != load[1] + text[3] - load[2]
        or any(image[pad[4] : pad[4] + pad[5]])
    ):
        raise ValueError("unqualified SDK IRAM padding file translation/bytes")
    return index, end


def extract_elf_objects(
    image: bytes, *, required_symbols: tuple[str, ...], sdk_layout_directory: Path
) -> ElfObjects:
    """Structurally bind exact raw symbol names; never admit a caller receipt.

    All allocated descriptors and sized FUNC/OBJECT records participate in
    ownership checks, including those not requested. Duplicate LOCAL names
    across translation units are allowed; a requested name must be unambiguous.
    Exact symbol aliases share storage, while partial subject aliases fail.
    """
    if (
        not isinstance(image, bytes)
        or len(image) < 52
        or image[:7] != b"\x7fELF\x01\x01\x01"
    ):
        raise ValueError("unsupported ELF32 little-endian identity")
    fields = struct.unpack_from("<HHIIIIIHHHHHH", image, 16)
    (
        type_,
        machine,
        version,
        _,
        phoff,
        shoff,
        _,
        ehsize,
        phsize,
        phnum,
        shsize,
        shnum,
        shstr,
    ) = fields
    if (
        (type_, machine, version, ehsize, phsize, shsize) != (2, 243, 1, 52, 32, 40)
        or not 0 < shnum < _RESERVED
        or not 0 < phnum < 0xFFFF
        or not 0 < shstr < shnum
    ):
        raise ValueError("unsupported ELF header/table counts")
    table_ranges = [
        (0, 52),
        _extent(phoff, phnum * 32, len(image)),
        _extent(shoff, shnum * 40, len(image)),
    ]
    if any(
        _overlap(a, b)
        for index, a in enumerate(table_ranges)
        for b in table_ranges[index + 1 :]
    ):
        raise ValueError("overlapping ELF header tables")
    sections = [
        struct.unpack_from("<10I", image, shoff + 40 * index) for index in range(shnum)
    ]
    programs = [
        struct.unpack_from("<8I", image, phoff + 32 * index) for index in range(phnum)
    ]
    if any(sections[0]):
        raise ValueError("unsupported ELF null section/extended indexes")

    def payload(section: tuple) -> bytes:
        if section[1] == 8:
            raise ValueError("NOBITS has no file payload")
        start, end = _extent(section[4], section[5], len(image))
        return image[start:end]

    if sections[shstr][1] != 3:
        raise ValueError("ELF section names require STRTAB")
    names = payload(sections[shstr])
    for section in sections:
        _string(names, section[0])
        _extent(section[3], section[5])
        if not _power(section[8]) or section[8] > 1 and section[3] % section[8]:
            raise ValueError("invalid section alignment")
        if section[1] != 8:
            raw = payload(section)
            # gABI permits empty STRTABs; every nonempty table has both
            # sentinel bytes, including tables with no current references.
            if section[1] == 3 and raw and (raw[0] or raw[-1]):
                raise ValueError("ELF STRTAB requires NUL first/last bytes")
    # Independently owned file-backed section payloads cannot alias each
    # other or descriptor tables, including unallocated debug sections.
    # LOAD containment is unrelated and legitimate. Multiple sh_link references
    # to one STRTAB index count its payload only once; NOBITS has none.
    metadata_ranges = list(table_ranges)
    for section in sections:
        if section[1] != 8 and section[5]:
            interval = _extent(section[4], section[5], len(image))
            if any(_overlap(interval, previous) for previous in metadata_ranges):
                raise ValueError("overlapping ELF metadata payload ownership")
            metadata_ranges.append(interval)
    loads = []
    for index, program in enumerate(programs):
        if program[0] != 1:
            continue
        _, offset, address, physical, filesz, memsz, flags, align = program
        _extent(address, memsz)
        _extent(physical, memsz)
        _extent(offset, filesz, len(image))
        if (
            filesz > memsz
            or not _power(align)
            or align > 1
            and offset % align != address % align
        ):
            raise ValueError("invalid LOAD extent/alignment/congruence")
        if flags & ~7:
            raise ValueError("unsupported LOAD flags")
        loads.append(index)
    iram = _iram_padding(image, sections, programs, names, sdk_layout_directory)
    reservation = _sdk_reservation(
        image, sections, programs, names, sdk_layout_directory
    )
    ignored_sections: set[int] = set()
    ignored_loads: set[int] = set()
    if reservation is not None:
        # The reviewed helper supplies exactly the qualified reservation owners.
        ignored_sections.add(reservation["dummy_index"])
        ignored_loads.add(reservation["reservation_load_index"])

    allocated = [index for index, row in enumerate(sections) if row[2] & 2 and row[5]]
    for index in allocated:
        if index in ignored_sections:
            continue
        row = sections[index]
        subject = _extent(row[3], row[5])
        competitors = [
            other
            for other in allocated
            if other != index
            and other not in ignored_sections
            and _overlap(subject, _extent(sections[other][3], sections[other][5]))
        ]
        if competitors:
            raise ValueError("partial/conflicting allocated section ownership")
        candidates = [
            owner
            for owner in loads
            if not (
                owner in ignored_loads
                and reservation is not None
                and index == reservation["text_index"]
            )
            and _overlap(subject, _extent(programs[owner][2], programs[owner][5]))
        ]
        if len(candidates) != 1:
            raise ValueError("ambiguous/missing LOAD ownership")
        owner = programs[candidates[0]]
        if not owner[2] <= subject[0] <= subject[1] <= owner[2] + owner[5]:
            raise ValueError("partial LOAD ownership")
        if not owner[6] & 4 or row[2] & 4 and not owner[6] & 1:
            raise ValueError("LOAD read/execute permissions disagree")
        if row[1] == 8:
            if subject[0] < owner[2] + owner[4] and (iram is None or index != iram[0]):
                raise ValueError("NOBITS overlaps file-backed LOAD extent")
        elif (
            row[1] != 1
            or subject[1] > owner[2] + owner[4]
            or row[4] != owner[1] + subject[0] - owner[2]
        ):
            raise ValueError("section/LOAD file translation disagreement")

    symbols = []
    raw_symbols = []
    for table in sections:
        if table[1] != 2:
            continue
        if (
            table[9] != 16
            or table[5] % 16
            or not 0 < table[6] < shnum
            or sections[table[6]][1] != 3
        ):
            raise ValueError("malformed ELF SYMTAB/linked STRTAB")
        strings, raw = payload(sections[table[6]]), payload(table)
        if not 1 <= table[7] <= len(raw) // 16 or raw[:16] != bytes(16):
            raise ValueError("invalid SYMTAB zero record/local boundary")
        for offset in range(0, len(raw), 16):
            name_offset, address, size, info, other, index = struct.unpack_from(
                "<IIIBBH", raw, offset
            )
            name = _string(strings, name_offset)
            binding, kind = info >> 4, info & 15
            if (offset // 16 < table[7]) != (binding == 0):
                raise ValueError("SYMTAB local partition disagrees with sh_info")
            raw_symbols.append((name, address, size, binding, kind, index, other))
            if binding not in (0, 1, 2) or kind not in (0, 1, 2, 3, 4) or other & ~3:
                raise ValueError("unsupported ELF symbol kind/binding")
            if (
                index >= _RESERVED
                and index != 0xFFF1
                or index < _RESERVED
                and index >= shnum
            ):
                raise ValueError("unsupported ELF symbol section index")
            _extent(address, size)
            if not size or kind not in (1, 2) or index in (0, 0xFFF1):
                continue
            row = sections[index]
            if iram is not None and (
                index == iram[0]
                or _overlap(
                    (address, address + size),
                    _extent(sections[iram[0]][3], sections[iram[0]][5]),
                )
            ):
                raise ValueError("FUNC/OBJECT subject inhabits SDK alignment padding")
            if not row[2] & 2:
                raise ValueError("sized symbol outside allocated section")
            if not row[3] <= address <= address + size <= row[3] + row[5]:
                raise ValueError("symbol crosses section end")
            if kind == 2 and (address & 1 or not row[2] & 4 or row[1] != 1):
                raise ValueError("invalid RVC function alignment/storage")
            data = (
                None
                if row[1] == 8
                else payload(row)[address - row[3] : address - row[3] + size]
            )
            symbols.append(ElfObject(name, address, size, index, binding, kind, data))
    if iram is not None:
        boundary = [item for item in raw_symbols if item[0] == "_iram_text_end"]
        if boundary != [("_iram_text_end", iram[1], 0, 1, 0, 0xFFF1, 0)]:
            raise ValueError("unbound SDK IRAM ABS end boundary")
    if not symbols:
        raise ValueError("missing ELF object symbols")
    ordered = sorted(symbols, key=lambda item: (item.address, item.size))
    previous = None
    for item in ordered:
        if previous is not None and item.address < previous.address + previous.size:
            if (item.address, item.size, item.section_index, item.kind, item.data) != (
                previous.address,
                previous.size,
                previous.section_index,
                previous.kind,
                previous.data,
            ):
                raise ValueError("partial/conflicting FUNC/OBJECT symbol storage")
        if (
            previous is None
            or item.address + item.size >= previous.address + previous.size
        ):
            previous = item
    if (
        not isinstance(required_symbols, tuple)
        or not required_symbols
        or any(not isinstance(name, str) or not name for name in required_symbols)
        or len(set(required_symbols)) != len(required_symbols)
    ):
        raise ValueError("invalid required raw symbol identities")
    result = {}
    for name in required_symbols:
        identities = [item for item in raw_symbols if item[0] == name]
        if len(identities) != 1:
            raise ValueError("missing/ambiguous required raw symbol identity")
        candidates = [item for item in symbols if item.raw_name == name]
        if len(candidates) != 1:
            raise ValueError("missing/ambiguous required raw symbol name")
        result[name] = candidates[0]
    return ElfObjects(result, hashlib.sha256(image).hexdigest())
