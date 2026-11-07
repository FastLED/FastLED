"""ELF-format parser controls; synthetic carriers are never build receipts.

The carriers preserve audited allocated section/LOAD geometry and selected real
instruction/data bytes. Other payload bytes and compact symbol/name tables are
synthetic. Full retained actual ELF preflight remains an independent root step.
"""

import copy
import hashlib
import importlib
import json
import struct
from dataclasses import dataclass
from pathlib import Path

import pytest


FIXTURES = Path(__file__).resolve().parents[1] / "fixtures" / "software_spi_audit"
CAPTURES = {
    "route": "esp32_c6_rv32_route_selected_v1.json",
    "native": "esp32_c6_rv32_native_selected_v1.json",
}


@dataclass
class Carrier:
    image: bytearray
    sections: list[list[int]]
    loads: list[list[int]]
    selected: list[dict]
    symbols: dict[str, int]
    shoff: int
    phoff: int
    sdk: Path

    def section(self, index: int, field: int, value: int) -> None:
        self.sections[index][field] = value
        struct.pack_into("<I", self.image, self.shoff + index * 40 + field * 4, value)

    def load(self, index: int, field: int, value: int) -> None:
        self.loads[index][field] = value
        struct.pack_into("<I", self.image, self.phoff + index * 32 + field * 4, value)

    def symbol(self, name: str, field: int, value: int) -> None:
        offset = self.symbols[name]
        fields = list(struct.unpack_from("<IIIBBH", self.image, offset))
        fields[field] = value
        struct.pack_into("<IIIBBH", self.image, offset, *fields)


def _module():
    return importlib.import_module("ci.software_spi_esp32_rv32_elf")


def _carrier(tmp_path: Path, kind: str = "route") -> Carrier:
    capture = json.loads((FIXTURES / CAPTURES[kind]).read_text())
    # Actual allocated descriptors, but NOT an actual ELF image: omitted bytes
    # are zero-filled and nonallocated debug tables are replaced, not trusted.
    sections = []
    for item in capture["section_headers"]:
        sections.append(
            [
                0,
                item["type"],
                item["flags"],
                item["address"],
                item["offset"] if item["flags"] & 2 else 0,
                item["size"] if item["flags"] & 2 else 0,
                0,
                0,
                item["alignment"],
                0,
            ]
        )
    loads = [
        [
            item[key]
            for key in (
                "type",
                "offset",
                "virtual_address",
                "physical_address",
                "file_size",
                "memory_size",
                "flags",
                "alignment",
            )
        ]
        for item in capture["program_loads"]
    ]
    end = max(load[1] + load[4] for load in loads)
    image = bytearray(end)
    selected = copy.deepcopy(capture["selected_symbols"])
    for item in selected:
        if item.get("bytes_hex") is not None:
            raw = bytes.fromhex(item["bytes_hex"])
            image[item["file_offset"] : item["file_offset"] + len(raw)] = raw
    section_names = bytearray(b"\0")
    for row, original in zip(sections, capture["section_headers"]):
        if original["index"] == 0:
            continue
        row[0] = len(section_names)
        section_names.extend(original["name"].encode() + b"\0")
    strings = bytearray(b"\0")
    symbol_bytes = bytearray(16)
    relative = {}
    for item in selected:
        name = item["raw_name"]
        offset = len(strings)
        strings.extend(name.encode() + b"\0")
        relative[name] = len(symbol_bytes)
        symbol_bytes.extend(
            struct.pack(
                "<IIIBBH",
                offset,
                item["address"],
                item["size"],
                item["binding"] << 4 | item["type"],
                item["other"],
                item["section_index"],
            )
        )
    # Synthetic raw ABS record for the real SDK boundary also visible in
    # both retained nm texts. It is not an actual raw-symbol-table capture.
    boundary = "_iram_text_end"
    relative[boundary] = len(symbol_bytes)
    symbol_bytes.extend(
        struct.pack("<IIIBBH", len(strings), 0x4080B650, 0, 0x10, 0, 0xFFF1)
    )
    strings.extend(boundary.encode() + b"\0")
    indices = {item["name"]: item["index"] for item in capture["section_headers"]}
    for name, data, type_, entry, link in (
        (".strtab", strings, 3, 0, 0),
        (".symtab", symbol_bytes, 2, 16, indices[".strtab"]),
        (".shstrtab", section_names, 3, 0, 0),
    ):
        index = indices[name]
        image.extend(bytes((-len(image)) % 4))
        sections[index] = [
            sections[index][0],
            type_,
            0,
            0,
            len(image),
            len(data),
            link,
            1 if type_ == 2 else 0,
            4 if type_ == 2 else 1,
            entry,
        ]
        image.extend(data)
    image.extend(bytes((-len(image)) % 4))
    shoff = len(image)
    image.extend(b"".join(struct.pack("<10I", *row) for row in sections))
    header = bytearray.fromhex(capture["elf_header_bytes_hex"])
    struct.pack_into("<II", header, 28, 52, shoff)
    struct.pack_into(
        "<HHHHHH",
        header,
        40,
        52,
        32,
        len(loads),
        40,
        len(sections),
        indices[".shstrtab"],
    )
    image[:52] = header
    for index, row in enumerate(loads):
        struct.pack_into("<8I", image, 52 + 32 * index, *row)
    sdk = tmp_path / "sdk-layout"
    sdk.mkdir(exist_ok=True)
    for name in ("memory.ld", "sections.ld"):
        (sdk / name).write_bytes((FIXTURES / f"esp32c6.{name}.txt").read_bytes())
    base = sections[indices[".symtab"]][4]
    return Carrier(
        image,
        sections,
        loads,
        selected,
        {name: base + offset for name, offset in relative.items()},
        shoff,
        52,
        sdk,
    )


def _extract(carrier: Carrier, names=None):
    if names is None:
        names = tuple(item["raw_name"] for item in carrier.selected)
    return _module().extract_elf_objects(
        bytes(carrier.image), required_symbols=names, sdk_layout_directory=carrier.sdk
    )


@pytest.mark.parametrize("kind", ["route", "native"])
def test_rv32_elf_structural_carrier_binds_real_selected_bytes_without_admission(
    tmp_path, kind
):
    carrier = _carrier(tmp_path, kind)
    result = _extract(carrier)
    assert result.scope == "structurally-bound-elf-objects"
    assert result.elf_sha256 == hashlib.sha256(carrier.image).hexdigest()
    assert result.factory_admission is False
    assert result.sdk_authenticated is False
    assert result.startup_zeroing_proven is False
    for item in carrier.selected:
        obj = result.objects[item["raw_name"]]
        assert (obj.address, obj.size, obj.section_index, obj.binding) == (
            item["address"],
            item["size"],
            item["section_index"],
            item["binding"],
        )
        if item.get("bytes_hex") is not None:
            assert obj.data == bytes.fromhex(item["bytes_hex"])
        else:
            assert obj.data is None  # NOBITS storage is not manufactured zeros.


@pytest.mark.parametrize(
    "offset,value",
    [(4, 2), (5, 2), (6, 0), (16, 3), (18, 94), (20, 0), (40, 0), (42, 0), (46, 0)],
)
def test_rv32_elf_rejects_wrong_identity_and_header_sizes(tmp_path, offset, value):
    carrier = _carrier(tmp_path)
    carrier.image[offset] = value
    with pytest.raises(ValueError):
        _extract(carrier)


@pytest.mark.parametrize(
    "change",
    [
        "truncated",
        "reserved-count",
        "extended-names",
        "extended-phnum",
        "table-alias",
        "string-oob",
        "unterminated",
        "symbol-entry-size",
        "symbol-link",
        "symbol-name",
        "symbol-index",
        "symbol-xindex",
        "symbol-kind",
        "symbol-overflow",
        "duplicate-name",
    ],
)
def test_rv32_elf_rejects_incoherent_tables_and_all_symbol_records(tmp_path, change):
    carrier = _carrier(tmp_path)
    item = carrier.selected[0]
    symtab = next(i for i, row in enumerate(carrier.sections) if row[1] == 2)
    strtab = carrier.sections[symtab][6]
    if change == "truncated":
        del carrier.image[-1:]
    elif change == "reserved-count":
        count = 0xFF00
        carrier.image.extend(bytes((count - len(carrier.sections)) * 40))
        struct.pack_into("<H", carrier.image, 48, count)
    elif change == "extended-names":
        struct.pack_into("<H", carrier.image, 50, 0xFFFF)
    elif change == "extended-phnum":
        struct.pack_into("<H", carrier.image, 44, 0xFFFF)
    elif change == "table-alias":
        struct.pack_into("<I", carrier.image, 32, carrier.phoff)
    elif change == "string-oob":
        carrier.section(strtab, 4, len(carrier.image) + 1)
    elif change == "unterminated":
        start, size = carrier.sections[strtab][4:6]
        carrier.image[start : start + size] = b"x" * size
    elif change == "symbol-entry-size":
        carrier.section(symtab, 9, 8)
    elif change == "symbol-link":
        carrier.section(symtab, 6, item["section_index"])
    elif change == "symbol-name":
        carrier.symbol(item["raw_name"], 0, carrier.sections[strtab][5])
    elif change in ("symbol-index", "symbol-xindex"):
        carrier.symbol(
            item["raw_name"], 5, 0xFF00 if change == "symbol-index" else 0xFFFF
        )
    elif change == "symbol-kind":
        carrier.symbol(item["raw_name"], 3, item["binding"] << 4 | 6)
    elif change == "symbol-overflow":
        carrier.symbol(item["raw_name"], 1, 0xFFFFFFFE)
        carrier.symbol(item["raw_name"], 2, 8)
    else:
        a, b = (carrier.symbols[x["raw_name"]] for x in carrier.selected[:2])
        carrier.image[b : b + 16] = carrier.image[a : a + 16]
    with pytest.raises(ValueError):
        _extract(carrier)


@pytest.mark.parametrize(
    "change",
    [
        "partial-section",
        "nobits-section",
        "partial-load",
        "memory-only-load",
        "load-mem-short",
        "load-file-short",
        "load-file-offset",
        "code-no-exec",
        "code-no-read",
        "bss-file-backed",
        "reservation-padding",
        "reservation-flags",
        "reservation-size",
        "reservation-type",
        "reservation-script",
    ],
)
def test_rv32_elf_checks_whole_intervals_even_unreached_and_sdk_reservation(
    tmp_path, change
):
    carrier = _carrier(tmp_path)
    target = next(item for item in carrier.selected if item["type"] == 2)
    section = carrier.sections[target["section_index"]]
    rx = next(i for i, row in enumerate(carrier.loads) if row[6] == 5)
    spare = next(i for i, row in enumerate(carrier.sections) if i and row[5] == 0)
    dummy = next(
        i
        for i, row in enumerate(carrier.sections)
        if row[1] == 8 and row[3] == carrier.loads[rx][2]
    )
    if change in ("partial-section", "nobits-section"):
        row = [
            0,
            8 if change == "nobits-section" else 1,
            2,
            target["address"] + 2,
            target["file_offset"] + 2,
            2,
            0,
            0,
            1,
            0,
        ]
        for field, value in enumerate(row):
            carrier.section(spare, field, value)
    elif change in ("partial-load", "memory-only-load"):
        # Replace unrelated RTC LOAD, retaining a coherent partially competing
        # descriptor (including memory-only ownership with no invented bytes).
        i = len(carrier.loads) - 1
        row = [
            1,
            target["file_offset"] + 2,
            target["address"] + 2,
            target["address"] + 2,
            0 if change == "memory-only-load" else 2,
            2,
            5,
            1,
        ]
        for field, value in enumerate(row):
            carrier.load(i, field, value)
    elif change == "load-mem-short":
        carrier.load(rx, 5, carrier.loads[rx][4] - 1)
    elif change == "load-file-short":
        carrier.load(rx, 4, 1)
    elif change == "load-file-offset":
        carrier.load(rx, 1, carrier.loads[rx][1] + 4)
    elif change in ("code-no-exec", "code-no-read"):
        carrier.load(rx, 6, 4 if change == "code-no-exec" else 1)
    elif change == "bss-file-backed":
        bss = next(
            i
            for i, row in enumerate(carrier.sections)
            if row[1] == 8 and row[3] < 0x42000000 and row[5]
        )
        carrier.section(bss, 1, 1)
    elif change == "reservation-padding":
        carrier.image[carrier.sections[dummy][4]] = 1
    elif change == "reservation-flags":
        carrier.section(dummy, 2, 7)
    elif change == "reservation-size":
        carrier.section(dummy, 5, carrier.sections[dummy][5] - 4)
    elif change == "reservation-type":
        carrier.section(dummy, 1, 1)
    else:
        path = carrier.sdk / "sections.ld"
        path.write_bytes(path.read_bytes() + b"\n/* changed */\n")
    with pytest.raises(ValueError):
        _extract(carrier)


def test_rv32_elf_accepts_distinct_raw_labels_of_identical_storage(tmp_path):
    carrier = _carrier(tmp_path)
    first, second = carrier.selected[:2]
    # Different names remain different identities; only storage is aliased.
    for field, key in ((1, "address"), (2, "size"), (5, "section_index")):
        carrier.symbol(second["raw_name"], field, first[key])
    carrier.symbol(second["raw_name"], 3, first["binding"] << 4 | first["type"])
    result = _extract(carrier)
    a, b = (result.objects[item["raw_name"]] for item in (first, second))
    assert (a.address, a.size, a.data) == (b.address, b.size, b.data)
    assert a.raw_name != b.raw_name
    assert result.factory_admission is False


@pytest.mark.parametrize("field,value", [(1, 0xFFFFFFFE), (2, 0xFFFFFFFF), (5, 0xFFFF)])
def test_rv32_elf_validates_unrequested_symbol_records_too(tmp_path, field, value):
    carrier = _carrier(tmp_path)
    hidden = carrier.selected[-1]["raw_name"]
    carrier.symbol(hidden, field, value)
    required = (carrier.selected[0]["raw_name"],)
    with pytest.raises(ValueError):
        _extract(carrier, required)


def test_rv32_elf_cannot_guess_missing_raw_entry_from_demangled_or_prefix_name(
    tmp_path,
):
    carrier = _carrier(tmp_path)
    with pytest.raises(ValueError, match="symbol|name|missing"):
        _extract(carrier, ("merge_route_bi",))


@pytest.mark.parametrize(
    "change",
    [
        "magic",
        "section-escape",
        "phoff-oob",
        "phcount-oob",
        "section-overflow",
        "load-overflow",
        "filesz-over-memsz",
        "section-alignment",
        "load-alignment",
        "load-congruence",
        "translation",
        "extra-symtab-link",
        "extra-symtab-name",
        "partial-symbol",
        "unrequested-section-conflict",
        "unrequested-load-conflict",
        "odd-function",
        "symbol-cross-end",
    ],
)
def test_rv32_elf_boundary_checks_all_descriptors_and_subjects(tmp_path, change):
    carrier = _carrier(tmp_path)
    functions = [item for item in carrier.selected if item["type"] == 2]
    target = functions[0]
    required = (functions[-1]["raw_name"],)
    spare = next(i for i, row in enumerate(carrier.sections) if i and row[5] == 0)
    owner = carrier.sections[target["section_index"]]
    rx = next(i for i, row in enumerate(carrier.loads) if row[6] == 5)
    symtab = next(i for i, row in enumerate(carrier.sections) if row[1] == 2)
    if change == "magic":
        carrier.image[0] = 0
    elif change == "section-escape":
        struct.pack_into("<H", carrier.image, 48, 0)
    elif change == "phoff-oob":
        struct.pack_into("<I", carrier.image, 28, len(carrier.image) - 1)
    elif change == "phcount-oob":
        struct.pack_into("<H", carrier.image, 44, 0xFFFE)
    elif change == "section-overflow":
        carrier.section(target["section_index"], 3, 0xFFFFFFFE)
        carrier.section(target["section_index"], 5, 4)
    elif change == "load-overflow":
        carrier.load(rx, 2, 0xFFFFFFFE)
        carrier.load(rx, 3, 0xFFFFFFFE)
    elif change == "filesz-over-memsz":
        carrier.load(rx, 5, carrier.loads[rx][4] - 1)
    elif change == "section-alignment":
        carrier.section(target["section_index"], 8, 3)
    elif change == "load-alignment":
        carrier.load(rx, 7, 3)
    elif change == "load-congruence":
        carrier.load(rx, 7, 8192)
        # File and VMA residues are deliberately made different, independent
        # of whether the real captured pair happens to agree modulo8192.
        carrier.load(
            rx, 1, (carrier.loads[rx][1] & ~8191) | ((carrier.loads[rx][2] + 4) & 8191)
        )
    elif change == "translation":
        # Keep the ELF LOAD aligned and file-backed, but translate its bytes
        # one full page away from the section's own declared file extent.
        carrier.load(rx, 1, carrier.loads[rx][1] + 4096)
    elif change in ("extra-symtab-link", "extra-symtab-name"):
        row = list(carrier.sections[symtab])
        # A separate file-backed table is structurally owned metadata; its
        # malformed record must be checked even without requested symbols.
        offset = len(carrier.image)
        carrier.image.extend(bytes(32))
        row[4:6] = [offset, 32]
        if change == "extra-symtab-link":
            row[6] = target["section_index"]
        else:
            strings = carrier.sections[row[6]]
            struct.pack_into(
                "<IIIBBH", carrier.image, offset + 16, strings[5], 0, 0, 0, 0, 0
            )
        for field, value in enumerate(row):
            carrier.section(spare, field, value)
    elif change == "partial-symbol":
        # A different raw function name owns only part of target's extent.
        other = functions[1]
        carrier.symbol(other["raw_name"], 1, target["address"] + 2)
        carrier.symbol(other["raw_name"], 2, 2)
        carrier.symbol(other["raw_name"], 5, target["section_index"])
    elif change in ("unrequested-section-conflict", "unrequested-load-conflict"):
        # Require a different function. The target subject still participates
        # in global interval checks despite being absent from required_names.
        if change == "unrequested-section-conflict":
            row = [0, 8, 2, target["address"] + 2, 0, 2, 0, 0, 1, 0]
            for field, value in enumerate(row):
                carrier.section(spare, field, value)
        else:
            index = len(carrier.loads) - 1
            row = [1, 0, target["address"] + 2, target["address"] + 2, 0, 2, 5, 1]
            for field, value in enumerate(row):
                carrier.load(index, field, value)
    elif change == "odd-function":
        required = (target["raw_name"],)
        carrier.symbol(target["raw_name"], 1, target["address"] + 1)
    else:
        required = (target["raw_name"],)
        carrier.symbol(target["raw_name"], 1, owner[3] + owner[5] - 2)
        carrier.symbol(target["raw_name"], 2, 4)
    with pytest.raises(ValueError):
        _extract(carrier, required)


@pytest.mark.parametrize("kind", ["function", "byte-object"])
@pytest.mark.parametrize("extra", [0, 1])
def test_rv32_elf_subject_exact_section_end_and_one_byte_over(tmp_path, kind, extra):
    carrier = _carrier(tmp_path)
    item = next(
        item
        for item in carrier.selected
        if item["type"] == (2 if kind == "function" else 1) and item.get("bytes_hex")
    )
    section = carrier.sections[item["section_index"]]
    width = 2 if kind == "function" else 1
    address = section[3] + section[5] - width
    carrier.symbol(item["raw_name"], 1, address)
    carrier.symbol(item["raw_name"], 2, width + extra)
    if extra:
        with pytest.raises(ValueError):
            _extract(carrier, (item["raw_name"],))
    else:
        result = _extract(carrier, (item["raw_name"],))
        obj = result.objects[item["raw_name"]]
        assert obj.address == address and obj.size == width
        if kind == "byte-object":
            assert address & 1  # Byte OBJECTs do not require word alignment.


def test_rv32_elf_allows_unrequested_duplicate_local_names(tmp_path):
    carrier = _carrier(tmp_path)
    first, second, requested = carrier.selected[:3]
    name = struct.unpack_from("<I", carrier.image, carrier.symbols[first["raw_name"]])[
        0
    ]
    carrier.symbol(first["raw_name"], 3, first["type"])
    carrier.symbol(second["raw_name"], 0, name)
    carrier.symbol(second["raw_name"], 3, second["type"])
    symtab = next(i for i, row in enumerate(carrier.sections) if row[1] == 2)
    carrier.section(symtab, 7, 3)  # Null + two LOCAL records precede GLOBALs.
    result = _extract(carrier, (requested["raw_name"],))
    assert requested["raw_name"] in result.objects


def test_rv32_elf_qualified_iram_alignment_padding_is_not_startup_data(tmp_path):
    carrier = _carrier(tmp_path)
    result = _extract(carrier)
    assert result.startup_zeroing_proven is False
    assert result.factory_admission is False
    # No selected FUNC/OBJECT is permitted to inhabit the linker-only pad.
    pad = next(row for row in carrier.sections if row[1] == 8 and row[3] == 0x4080B64E)
    assert pad[5] == 2
    assert not any(
        pad[3] <= item.address < pad[3] + pad[5] for item in result.objects.values()
    )
    assert all(
        item.data is None
        for item in result.objects.values()
        if carrier.sections[item.section_index][1] == 8
    )


@pytest.mark.parametrize(
    "change",
    [
        "nonzero",
        "flags",
        "type",
        "extent",
        "adjacency",
        "alignment",
        "script",
        "competing-owner",
        "subject-in-padding",
        "boundary-value",
        "boundary-index",
        "boundary-name",
    ],
)
def test_rv32_elf_rejects_unqualified_iram_alignment_padding(tmp_path, change):
    carrier = _carrier(tmp_path)
    pad_index = next(
        i
        for i, row in enumerate(carrier.sections)
        if row[1] == 8 and row[3] == 0x4080B64E
    )
    pad = carrier.sections[pad_index]
    if change == "nonzero":
        carrier.image[pad[4]] = 1
    elif change == "flags":
        carrier.section(pad_index, 2, 7)
    elif change == "type":
        carrier.section(pad_index, 1, 1)
    elif change == "extent":
        carrier.section(pad_index, 5, 3)
    elif change == "adjacency":
        carrier.section(pad_index, 3, pad[3] - 2)
    elif change == "alignment":
        carrier.section(pad_index, 8, 2)
    elif change == "script":
        path = carrier.sdk / "sections.ld"
        path.write_bytes(path.read_bytes() + b"\n/* modified alignment contract */\n")
    elif change == "competing-owner":
        spare = next(i for i, row in enumerate(carrier.sections) if i and not row[5])
        for field, value in enumerate([0, 8, 2, pad[3], 0, 1, 0, 0, 1, 0]):
            carrier.section(spare, field, value)
    elif change.startswith("boundary-"):
        field, value = {
            "boundary-value": (1, pad[3]),
            "boundary-index": (5, pad_index),
            "boundary-name": (0, 0),
        }[change]
        carrier.symbol("_iram_text_end", field, value)
    else:
        item = carrier.selected[0]
        carrier.symbol(item["raw_name"], 1, pad[3])
        carrier.symbol(item["raw_name"], 2, 1)
        carrier.symbol(item["raw_name"], 5, pad_index)
    with pytest.raises(ValueError):
        _extract(carrier)


@pytest.mark.parametrize(
    "change",
    ["symbol-zero-value", "symbol-zero-name", "local-after-info", "global-before-info"],
)
def test_rv32_elf_requires_zero_symbol_and_exact_local_partition(tmp_path, change):
    carrier = _carrier(tmp_path)
    table = next(i for i, row in enumerate(carrier.sections) if row[1] == 2)
    start = carrier.sections[table][4]
    if change == "symbol-zero-value":
        struct.pack_into("<I", carrier.image, start + 4, 1)
    elif change == "symbol-zero-name":
        struct.pack_into("<I", carrier.image, start, 1)
    elif change == "local-after-info":
        item = carrier.selected[-1]
        carrier.symbol(item["raw_name"], 3, item["type"])
    else:
        carrier.section(table, 7, 2)
    with pytest.raises(ValueError):
        _extract(carrier)


@pytest.mark.parametrize("kind", ["zero-size", "absolute", "notype"])
def test_rv32_elf_required_identity_cannot_hide_conflicting_raw_records(tmp_path, kind):
    carrier = _carrier(tmp_path)
    first, second = carrier.selected[:2]
    name = struct.unpack_from("<I", carrier.image, carrier.symbols[first["raw_name"]])[
        0
    ]
    carrier.symbol(second["raw_name"], 0, name)
    if kind in ("zero-size", "absolute"):
        carrier.symbol(second["raw_name"], 2, 0)
    if kind == "absolute":
        carrier.symbol(second["raw_name"], 5, 0xFFF1)
    if kind == "notype":
        carrier.symbol(second["raw_name"], 3, second["binding"] << 4)
    with pytest.raises(ValueError, match="identity|ambiguous|duplicate|symbol name"):
        _extract(carrier, (first["raw_name"],))


@pytest.mark.parametrize(
    "change", ["string-string-partial", "symtab-string-partial", "string-header"]
)
def test_rv32_elf_rejects_coherent_metadata_payload_aliases(tmp_path, change):
    carrier = _carrier(tmp_path)
    spare = [i for i, row in enumerate(carrier.sections) if i and not row[5]][:2]
    offset = len(carrier.image)
    carrier.image.extend(bytes(32))
    if change == "string-string-partial":
        carrier.image[offset : offset + 9] = b"\0abc\0xyz\0"
        rows = [
            [0, 3, 0, 0, offset, 5, 0, 0, 1, 0],
            [0, 3, 0, 0, offset + 4, 5, 0, 0, 1, 0],
        ]
    elif change == "symtab-string-partial":
        original = next(row for row in carrier.sections if row[1] == 2)
        rows = [
            [0, 2, 0, 0, offset, 16, original[6], 1, 4, 16],
            [0, 3, 0, 0, offset + 12, 8, 0, 0, 1, 0],
        ]
    else:
        # EI_PAD byte7 is zero: a syntactically valid one-byte STRTAB that
        # nevertheless competes with the ELF header's owned file interval.
        rows = [[0, 3, 0, 0, 7, 1, 0, 0, 1, 0]]
    for index, row in zip(spare, rows):
        for field, value in enumerate(row):
            carrier.section(index, field, value)
    with pytest.raises(ValueError):
        _extract(carrier)


def test_rv32_elf_allows_multiple_tables_referencing_same_string_table(tmp_path):
    carrier = _carrier(tmp_path)
    original = next(row for row in carrier.sections if row[1] == 2)
    spare = next(i for i, row in enumerate(carrier.sections) if i and not row[5])
    offset = len(carrier.image)
    carrier.image.extend(bytes(16))  # Independent null-only SYMTAB.
    row = [0, 2, 0, 0, offset, 16, original[6], 1, 4, 16]
    for field, value in enumerate(row):
        carrier.section(spare, field, value)
    result = _extract(carrier)
    assert result.factory_admission is False


@pytest.mark.parametrize("table_kind", ["symbol-names", "section-names", "unused"])
@pytest.mark.parametrize("edge", ["first", "last"])
def test_rv32_elf_all_string_tables_require_nul_sentinels(tmp_path, table_kind, edge):
    carrier = _carrier(tmp_path)
    if table_kind == "symbol-names":
        symbols = next(row for row in carrier.sections if row[1] == 2)
        index = symbols[6]
    elif table_kind == "section-names":
        index = struct.unpack_from("<H", carrier.image, 50)[0]
    else:
        index = next(i for i, row in enumerate(carrier.sections) if i and not row[5])
        offset = len(carrier.image)
        carrier.image.extend(b"\0unused\0\0")
        row = [0, 3, 0, 0, offset, 9, 0, 0, 1, 0]
        for field, value in enumerate(row):
            carrier.section(index, field, value)
    row = carrier.sections[index]
    if edge == "last" and table_kind != "unused":
        # Add an unused final sentinel byte in an independent metadata extent.
        # The previous terminator and every referenced string remain intact.
        payload = bytes(carrier.image[row[4] : row[4] + row[5]]) + b"\0"
        offset = len(carrier.image)
        carrier.image.extend(payload)
        carrier.section(index, 4, offset)
        carrier.section(index, 5, len(payload))
        row = carrier.sections[index]
    carrier.image[row[4] + (row[5] - 1 if edge == "last" else 0)] = ord("x")
    # First-byte corruption leaves later NULs intact; last-byte corruption is
    # outside all referenced strings, so decoding them cannot hide the rule.
    with pytest.raises(ValueError):
        _extract(carrier)


@pytest.mark.parametrize(
    "target",
    ["header", "program-headers", "section-headers", "metadata", "other-payload"],
)
def test_rv32_elf_file_payload_ownership_includes_unallocated_progbits(
    tmp_path, target
):
    carrier = _carrier(tmp_path)
    spare = next(i for i, row in enumerate(carrier.sections) if i and not row[5])
    if target == "header":
        offset = 8
    elif target == "program-headers":
        offset = carrier.phoff + 4
    elif target == "section-headers":
        offset = carrier.shoff + 4
    elif target == "metadata":
        symbols = next(row for row in carrier.sections if row[1] == 2)
        offset = symbols[4] + 4
    else:
        obj = next(item for item in carrier.selected if item.get("bytes_hex"))
        offset = obj["file_offset"] + 1
    # Nonallocated debug bytes have no competing VMA. Their conflicting FILE
    # ownership still cannot be ignored merely because no code reaches them.
    row = [0, 1, 0, 0, offset, 2, 0, 0, 1, 0]
    for field, value in enumerate(row):
        carrier.section(spare, field, value)
    with pytest.raises(ValueError):
        _extract(carrier)


def test_rv32_elf_exact_storage_alias_cannot_change_func_into_object(tmp_path):
    carrier = _carrier(tmp_path)
    first, second = [item for item in carrier.selected if item["type"] == 2][:2]
    for field, key in ((1, "address"), (2, "size"), (5, "section_index")):
        carrier.symbol(second["raw_name"], field, first[key])
    carrier.symbol(second["raw_name"], 3, second["binding"] << 4 | 1)
    with pytest.raises(ValueError):
        _extract(carrier)


def test_rv32_elf_unused_empty_string_table_is_valid(tmp_path):
    carrier = _carrier(tmp_path)
    spare = next(i for i, row in enumerate(carrier.sections) if i and not row[5])
    for field, value in enumerate([0, 3, 0, 0, 0, 0, 0, 0, 1, 0]):
        carrier.section(spare, field, value)
    result = _extract(carrier)
    assert result.factory_admission is False
