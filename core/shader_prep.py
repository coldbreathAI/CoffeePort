"""Generate optional, per-game sources for the Switch shader compiler."""

import hashlib
import os
import struct
import subprocess
import tempfile
import time
import zlib
from itertools import pairwise
from pathlib import Path

from .build import CREATE, ROOT
from .catalog import linked

HOST = ROOT / "tools/shaders/coffee-shaders.exe"
HOST_SHA = "f2c8a383062c99dd64772457f031da9879f04bdefe3caecb7d14e1ee15825a50"
MAX_FILE = 8 << 20
MAX_RECORDS = 4096
MAX_DATA = 16 << 20
MAX_GLSL = 2 << 20
MAX_CONTAINER_BYTES = 64 << 20
MAX_CONTAINER_FILES = 1024
MAX_PACKAGE = 32 << 20
MAX_EXPANDED = 192 << 20
MAX_CANDIDATE_BYTES = 64 << 20
UE3_MAGIC = b"\x9e\x2a\x83\xc1"
CONTAINER_TYPES = {
    ".bin",
    ".dat",
    ".arc",
    ".sarc",
    ".pak",
    ".pack",
    ".cache",
    ".szs",
    ".yaz0",
}
MAX_ARCHIVE_MEMBERS = 16384
MAX_ARCHIVE_DEPTH = 6
MAX_YAZ_SECONDS = 8.0
GFD_PREFIX = struct.pack(">4sII", b"Gfx2", 32, 7)
GFD_HEADER = struct.Struct(">4s7I")
MASK64 = (1 << 64) - 1
TEXTURE_UNITS = 18


def volume_mask(block):
    """Gfx2 7.1 GX2PixelShader sampler variables. Ignore stripped or invalid metadata."""
    if len(block) < 0xE8 + 40:
        return 0
    count, table = struct.unpack_from(">II", block, 0xD0)
    if not 0 < count <= TEXTURE_UNITS or table >> 20 != 0xD06 or table % 4:
        return 0
    offset = table & 0xFFFFF
    tag, size, _, end, base, length, strings, _, fixes, pointers = struct.unpack_from(
        ">10I", block, len(block) - 40
    )
    start = strings & 0xFFFFF
    if (
        tag != 0x7D424C4B
        or size != 40
        or base != 0xD0600000
        or strings >> 20 != 0xD06
        or not 0xE8 <= offset <= start - count * 12
        or end != start + length
        or pointers != base | end
        or end + fixes * 4 > len(block) - 40
    ):
        return 0
    seen = mask = 0
    for i in range(count):
        ref, kind, slot = struct.unpack_from(">III", block, offset + 12 * i)
        name = ref & 0xFFFFF
        if (
            slot >= TEXTURE_UNITS
            or seen & (1 << slot)
            or ref >> 20 != 0xCA7
            or not start <= name < end
            or not name < block.find(b"\0", name, min(name + 256, end))
        ):
            return 0
        seen |= 1 << slot
        if kind == 3:  # GX2SamplerVarType::Sampler3D
            mask |= 1 << slot
    return mask


def pixel_records(data):
    """Only matched GFD pixel header/program pairs. Reject ambiguous blocks."""
    header = GFD_HEADER
    if not 32 <= len(data) <= MAX_FILE:
        return []
    magic, n, major, minor, gpu, _, _, _ = header.unpack_from(data)
    if magic != b"Gfx2" or n != 32 or major != 7 or minor > 1 or gpu != 2:
        return []
    pending = {}
    records = []
    for _ in range(4096):
        if n + 32 > len(data):
            return []
        block, size, ma, mi, kind, length, key, index = header.unpack_from(data, n)
        n += 32
        if block != b"BLK{" or size != 32 or ma != 1 or mi or length > len(data) - n:
            return []
        if kind == 1:
            return records if not pending and not length and n == len(data) else []
        if kind == 6:
            if length < 176 or (key, index) in pending:
                return []
            words = struct.unpack_from(">44I", data, n)
            if words[4] > 32 or words[2] & 63 > 32 or words[43] > 1:
                return []
            volumes = volume_mask(data[n : n + length]) if minor == 1 else 0
            pending[key, index] = words, volumes
        if kind == 7:
            pair = pending.pop((key, index), None)
            if pair is None:
                return []
            words, volumes = pair
            if not 8 <= length <= 0x40000 or length % 8 or words[41] != length:
                return []
            records.append(
                struct.pack("<43I", length, words[43] | (volumes << 1), *words[:41])
                + data[n : n + length]
            )
        n += length
    return []


# Legacy LZO1X stream format (v0): https://docs.kernel.org/staging/lzo.html
def unpack_lzo1x(src, expected):
    """Decode a single legacy LZO1X v0 stream from an Unreal package block."""
    if not 0 < expected <= 131072 or not src:
        raise ValueError("Invalid LZO block size")
    output = bytearray()
    cursor = 0

    def extended(mask):
        nonlocal cursor
        size = mask
        while src[cursor] == 0:
            size += 255
            cursor += 1
            if size > expected:
                raise ValueError("Exceeded LZO block size")
        cursor += 1
        return size + src[cursor - 1]

    literals = 0
    if src[0] > 17:
        literals = src[0] - 17
        cursor = 1
    try:
        while True:
            if literals:
                if cursor + literals > len(src) or len(output) + literals > expected:
                    raise ValueError("Truncated LZO literal")
                output.extend(src[cursor : cursor + literals])
                cursor += literals
            token = src[cursor]
            cursor += 1
            if token < 16 and not literals:
                literals = 3 + (token or extended(15))
                continue
            if token < 16:
                distance = (src[cursor] << 2) + (token >> 2) + 1
                cursor += 1
                length = 2
                if literals >= 4:
                    length = 3
                    distance += 2048
                literals = token & 3
            elif token >= 64:
                length = (token >> 5) + 1
                distance = (src[cursor] << 3) + ((token >> 2) & 7) + 1
                cursor += 1
                literals = token & 3
            else:
                mask = 31 if token >= 32 else 7
                length = 2 + ((token & mask) or extended(mask))
                ref = src[cursor] | (src[cursor + 1] << 8)
                cursor += 2
                literals = ref & 3
                if token >= 32:
                    distance = (ref >> 2) + 1
                else:
                    distance = 16384 + ((token & 8) << 11) + (ref >> 2)
                    if distance == 16384:
                        if (
                            token != 17
                            or ref
                            or cursor != len(src)
                            or len(output) != expected
                        ):
                            raise ValueError("Invalid LZO terminator")
                        return output
            start = len(output) - distance
            if start < 0 or len(output) + length > expected:
                raise ValueError("Invalid LZO dictionary reference")
            match = output[start : start + length]
            if length > distance:
                match = (match * ((length + distance - 1) // distance))[:length]
            output.extend(match)
    except IndexError as exc:
        raise ValueError("Truncated LZO stream") from exc


def ue3_lzo_table(data):
    """Recognize big-endian Unreal packages by their complete chunk table."""
    if not data.startswith(UE3_MAGIC):
        return []
    # Variable package versions, strings and generation tables precede the
    # compression flags. Require contiguous, in-file chunks with their own
    # matching size headers before accepting any candidate.
    cursor = 12
    for _ in range(128):
        flag = data.find(b"\0\0\0\2", cursor, 65536)
        if flag < 0 or flag + 8 > len(data):
            return []
        cursor = flag + 4
        count = struct.unpack_from(">I", data, cursor)[0]
        table_end = cursor + 4 + count * 16
        if not 1 <= count <= 512 or table_end > len(data):
            continue
        chunks = []
        end = table_end
        plain_end = 0
        for offset in range(cursor + 4, table_end, 16):
            dest, raw, start, size = struct.unpack_from(">4I", data, offset)
            if (
                start < end
                or start + size > len(data)
                or size < 24
                or not raw
                or (chunks and (dest != plain_end or start != end))
                or (not chunks and dest + 16 * count != start)
            ):
                break
            magic, width, stored, expected = struct.unpack_from(">4sIII", data, start)
            if (
                magic != UE3_MAGIC
                or width not in (32768, 65536, 131072)
                or expected != raw
            ):
                break
            blocks = (raw + width - 1) // width
            if 16 + 8 * blocks + stored != size:
                break
            chunks.append((start, size, raw, width, blocks))
            plain_end = dest + raw
            end = start + size
        else:
            return chunks
    return []


def unpack_ue3(data, chunks, checkpoint):
    """Decode consecutive blocks together so a GFD can cross a block boundary."""
    if not chunks or sum(row[2] for row in chunks) > MAX_PACKAGE:
        raise ValueError("Exceeded shader package limit")
    output = bytearray()
    for start, size, remaining, width, blocks in chunks:
        pos = start + 16 + 8 * blocks
        for block in range(blocks):
            checkpoint()
            n, m = struct.unpack_from(">II", data, start + 16 + 8 * block)
            if m != min(width, remaining) or not n or pos + n > start + size:
                raise ValueError("Invalid shader block sizes")
            output.extend(unpack_lzo1x(data[pos : pos + n], m))
            pos += n
            remaining -= m
        if pos != start + size or remaining:
            raise ValueError("Incomplete shader package")
    return output


def embedded_gfd(data, checkpoint, *, allow_single=False):
    """Find complete GFD frames in a raw bank without trusting container offsets."""
    cursor = 0
    for _ in range(MAX_RECORDS * 2):
        start = data.find(GFD_PREFIX, cursor)
        if start < 0 or start + 64 > len(data):
            return
        checkpoint()
        cursor = start + len(GFD_PREFIX)
        _, _, _, minor, gpu, _, _, _ = GFD_HEADER.unpack_from(data, start)
        if minor > 1 or gpu != 2:
            continue
        end = start + 32
        kinds = []
        # A standard pair takes five blocks. Keep malformed candidates cheap
        # even if many markers occur inside the same compressed bank.
        for _ in range(64):
            if end + 32 > len(data):
                break
            tag, size, ma, mi, kind, n, _, _ = GFD_HEADER.unpack_from(data, end)
            end += 32
            if tag != b"BLK{" or size != 32 or ma != 1 or mi or n > len(data) - end:
                break
            end += n
            kinds.append(kind)
            if kind == 1:
                if n or len(kinds) < 3:
                    break
                if not allow_single and not start and end == len(data):
                    break
                # The host needs a VS and PS in the same frame. Independent
                # vertex programs require the draw state observed at runtime.
                yield bytes(data[start:end]), kinds == [3, 5, 6, 7, 1]
                cursor = end
                break


def sharcfb_pixels(data, checkpoint):
    """Read inline GX2 binaries as in native/src/platform/shader_scan_switch.cpp.

    https://nintendo-formats.com/libs/agl/sharcfb.html
    The Wii U's BAHS container holds little-endian structs and *relative*
    program pointers. Keep the microcode bytes in their original order.
    """
    if len(data) < 32 or data[:4] != b"BAHS":
        return []
    version, size, endian, reserved, name = struct.unpack_from("<5I", data, 4)
    section = 24 + name
    if (
        not 0 < version <= 8
        or size != len(data)
        or endian != 1
        or reserved
        or not name
        or section + 8 > size
        or data[section - 1]
    ):
        return []
    length, count = struct.unpack_from("<II", data, section)
    end = section + length
    if count > 32768 or length < 8 + 16 * count or end > size:
        return []
    at = section + 8
    records = []
    for i in range(count):
        if i % 128 == 0:
            checkpoint()
        if at + 16 > end:
            return []
        stride, stage, offset, span = struct.unpack_from("<4I", data, at)
        base = at + 16
        at += stride
        if stride < 16 + span or at > end:
            return []
        # A vertex candidate also needs a fetch layout and matching pixel
        # state. Never invent them from adjacent archive entries.
        if stage != 1 or offset not in (0, 16) or span < 0xB0:
            continue
        words = struct.unpack_from("<44I", data, base)
        n, ptr, mode = words[41:]
        if (
            words[4] > 32
            or words[2] & 63 > 32
            or mode > 1
            or not 8 <= n <= 0x40000
            or n % 8
            or ptr < 0xB0
            or ptr % 4
            or ptr + n > span
        ):
            continue
        records.append(
            struct.pack("<43I", n, mode, *words[:41])
            + data[base + ptr : base + ptr + n]
        )
    return records if at == end else []


def unpack_yaz0(data, expected, checkpoint):
    """Decode one bounded Yaz0 member, including overlapping copies."""
    if (
        len(data) < 16
        or data[:4] != b"Yaz0"
        or not 0 < expected <= MAX_PACKAGE
        or struct.unpack_from(">I", data, 4)[0] != expected
    ):
        raise ValueError("Invalid Yaz0 header")
    out = bytearray()
    at, poll = 16, 0
    try:
        while len(out) < expected:
            if len(out) >= poll:
                checkpoint()
                poll = len(out) + 65536
            flags = data[at]
            at += 1
            if flags == 255 and len(out) + 8 <= expected and at + 8 <= len(data):
                out.extend(data[at : at + 8])
                at += 8
                continue
            for bit in range(7, -1, -1):
                if len(out) == expected:
                    break
                if flags & (1 << bit):
                    out.append(data[at])
                    at += 1
                    continue
                high, low = data[at], data[at + 1]
                at += 2
                distance = ((high & 15) << 8) + low + 1
                length = high >> 4
                if length:
                    length += 2
                else:
                    length = data[at] + 18
                    at += 1
                if distance > len(out) or len(out) + length > expected:
                    raise ValueError("Invalid Yaz0 copy")
                start = len(out) - distance
                match = out[start : start + length]
                if length > distance:
                    match = (match * ((length + distance - 1) // distance))[:length]
                out.extend(match)
    except IndexError as exc:
        raise ValueError("Truncated Yaz0 data") from exc
    if len(data) - at > 255 or any(data[at:]):
        raise ValueError("Unexpected Yaz0 tail")
    return out


def sarc_ranges(data, limit):
    """Validate the entire table before visiting a member. Never extract paths."""
    if len(data) < 40 or data[:4] != b"SARC":
        return []
    order = {b"\xfe\xff": ">", b"\xff\xfe": "<"}.get(bytes(data[6:8]))
    if not order:
        return []
    header, _, size, base, version = struct.unpack_from(order + "HHIIH", data, 4)
    if header != 20 or size != len(data) or version != 0x100 or base > size:
        return []
    magic, width, count = struct.unpack_from(order + "4sHH", data, header)
    names = 32 + 16 * count
    if (
        magic != b"SFAT"
        or width != 12
        or count > limit
        or names + 8 > base
        or struct.unpack_from(order + "4sH", data, names) != (b"SFNT", 8)
    ):
        return []
    members = []
    for at in range(32, names, 16):
        first, last = struct.unpack_from(order + "II", data, at + 8)
        if first > last or base + last > size:
            return []
        members.append((base + first, base + last))
    members.sort()
    if any(left[1] > right[0] for left, right in pairwise(members)):
        return []
    return members


class ArchiveReader:
    """Share expansion, member and decode budgets across one entire port."""

    def __init__(self, checkpoint):
        self.checkpoint = checkpoint
        self.expanded = MAX_EXPANDED
        self.members = MAX_ARCHIVE_MEMBERS
        self.yaz_seconds = MAX_YAZ_SECONDS

    def walk(self, data, depth=0):
        if depth > MAX_ARCHIVE_DEPTH or len(data) < 8:
            return
        self.checkpoint()
        if data[:4] == b"Yaz0":
            n = struct.unpack_from(">I", data, 4)[0]
            if n > min(self.expanded, MAX_PACKAGE) or self.yaz_seconds <= 0:
                return
            self.expanded -= n
            start = time.monotonic()

            def poll():
                self.checkpoint()
                if time.monotonic() - start > self.yaz_seconds:
                    raise ValueError("Yaz0 time budget exhausted")

            try:
                plain = unpack_yaz0(data, n, poll)
            except ValueError:
                return
            finally:
                self.yaz_seconds -= time.monotonic() - start
            yield from self.walk(memoryview(plain), depth + 1)
        elif data[:4] == b"SARC":
            members = sarc_ranges(data, self.members)
            self.members -= len(members)
            for start, end in members:
                yield from self.walk(data[start:end], depth + 1)
        elif data[:4] == b"BAHS":
            yield data, False, True
        elif data[:4] == b"Gfx2" and len(data) <= MAX_FILE:
            yield bytes(data), True, True


def shader_candidates(folder, checkpoint):
    # Give standalone shaders priority. Then scan named shader banks ahead of
    # other binary archives, with a shared I/O budget across the whole game.
    banks, archives = [], []
    for path, dirs, filenames in os.walk(folder):
        checkpoint()
        root = Path(path)
        dirs[:] = sorted(d for d in dirs if not linked(root / d))
        for name in sorted(filenames):
            file = root / name
            if not name.lower().endswith((".gsh", ".gfd")):
                if (
                    "shader" in name.lower()
                    or file.suffix.lower() == ".sharcfb"
                    or (
                        "shader" in root.name.lower()
                        and file.suffix.lower() in CONTAINER_TYPES
                    )
                ):
                    if len(banks) < MAX_CONTAINER_FILES:
                        banks.append(file)
                elif (
                    file.suffix.lower() in CONTAINER_TYPES
                    and len(archives) < MAX_CONTAINER_FILES
                ):
                    archives.append(file)
                continue
            checkpoint()
            raw = b""
            if not linked(file) and file.is_file() and file.stat().st_size <= MAX_FILE:
                with file.open("rb") as stream:
                    raw = stream.read(MAX_FILE + 1)
            yield raw, True, False
    remaining = MAX_CONTAINER_BYTES
    reader = ArchiveReader(checkpoint)
    for file in (banks + archives)[:MAX_CONTAINER_FILES]:
        checkpoint()
        if remaining < 16:
            return
        try:
            if linked(file) or not file.is_file():
                continue
            size = file.stat().st_size
            if not 16 <= size <= min(MAX_FILE, remaining):
                continue
            remaining -= size
            with file.open("rb") as stream:
                data = stream.read(size)
        except OSError:
            # Optional archives must never discard already collected shaders.
            continue
        if len(data) != size:
            continue
        if data.startswith((b"BAHS", b"SARC", b"Yaz0")):
            yield from reader.walk(memoryview(data))
            continue
        chunks = ue3_lzo_table(data)
        if not chunks and data.startswith(UE3_MAGIC) and data.find(UE3_MAGIC, 4) >= 0:
            # A damaged or unsupported compressed package can contain raw
            # literal runs. Do not interpret them as independently framed files.
            continue
        if chunks:
            needed = sum(row[2] for row in chunks)
            if needed > min(reader.expanded, MAX_PACKAGE):
                continue
            reader.expanded -= needed
            try:
                data = unpack_ue3(data, chunks, checkpoint)
            except ValueError:
                continue
        explicit = bool(chunks) or "shader" in file.name.lower()
        for raw, paired in embedded_gfd(data, checkpoint, allow_single=explicit):
            yield raw, paired, bool(chunks)


def collect(folder, checkpoint, inventory=None):
    found = skipped = total = 0
    programs, pairs = {}, {}
    pair_bytes = 0
    if not folder.is_dir() or linked(folder):
        return programs, pairs, found, skipped
    # Give standalone and global programs first choice of the limited GPU
    # preparation list. Then prefer programs repeated in compressed banks,
    # preserving discovery order for ties instead of filling up on bank one.
    ranked = {}
    candidate_bytes = 0
    for raw, paired, compressed in shader_candidates(folder, checkpoint):
        if raw[:4] == b"BAHS":
            records = sharcfb_pixels(raw, checkpoint)
            if inventory is not None and records:
                inventory["sharcfb"] = inventory.get("sharcfb", 0) + len(records)
            if not records:
                continue
        else:
            found += 1
            records = pixel_records(raw)
        if (
            paired
            and len(records) == 1
            and raw[12:16] == b"\0\0\0\1"
            and len(raw) <= 4 << 20
            and len(pairs) < MAX_RECORDS // 2
            and pair_bytes + len(raw) <= MAX_DATA
            and raw not in pairs
        ):
            pairs[raw] = None
            pair_bytes += len(raw)
        if not records:
            skipped += 1
        for record in records:
            if record in programs:
                continue
            if compressed:
                if record in ranked:
                    ranked[record] += 1
                elif (
                    len(ranked) < 32768
                    and candidate_bytes + len(record) <= MAX_CANDIDATE_BYTES
                ):
                    ranked[record] = 1
                    candidate_bytes += len(record)
                else:
                    skipped += 1
                continue
            if len(programs) >= MAX_RECORDS or total + len(record) > MAX_DATA:
                return programs, pairs, found, skipped + 1
            programs[record] = None
            total += len(record)
    for record in sorted(ranked, key=ranked.get, reverse=True):
        if record in programs:
            continue
        if len(programs) >= MAX_RECORDS or total + len(record) > MAX_DATA:
            skipped += 1
            continue
        programs[record] = None
        total += len(record)
    return programs, pairs, found, skipped


def glsl_hash(data, vertex=False):
    # Same 64-bit stage key as hash_bytes in gfx/deko/shaders_dk.cpp.
    h = 0x1111 if vertex else 0x2222
    end = len(data) // 8 * 8
    for (word,) in struct.iter_unpack("<Q", memoryview(data)[:end]):
        h = ((h ^ word) * 0xFF51AFD7ED558CCD) & MASK64
        h ^= h >> 32
    for byte in data[end:]:
        h = ((h ^ byte) * 0x100000001B3) & MASK64
    return h ^ (h >> 29)


def pack_sources(
    stream, count, checkpoint, vertex=False, limit=MAX_RECORDS, space=MAX_DATA
):
    if stream.read(4) != b"CGL1":
        raise ValueError("Invalid shader host output")
    hashes = set()
    result = bytearray(b"WGS1")
    for _ in range(count):
        checkpoint()
        field = stream.read(4)
        if len(field) != 4:
            raise ValueError("Truncated shader list")
        n = struct.unpack("<I", field)[0]
        if not n:
            continue
        if n > MAX_GLSL:
            raise ValueError("Oversized shader")
        glsl = stream.read(n)
        if len(glsl) != n or b"\0" in glsl or b"void main" not in glsl:
            raise ValueError("Invalid shader source")
        key = glsl_hash(glsl, vertex)
        if key in hashes:
            continue
        packed = zlib.compress(glsl)
        if len(hashes) >= limit or len(result) + 18 + len(packed) > space:
            return result, len(hashes)
        result += struct.pack("<BBQII", 1, int(vertex), key, len(packed), n) + packed
        hashes.add(key)
    if stream.read(1):
        raise ValueError("Unexpected shader data")
    return result, len(hashes)


def translate(
    programs, work, checkpoint, vertex=False, limit=MAX_RECORDS, space=MAX_DATA
):
    if linked(HOST) or hashlib.sha256(HOST.read_bytes()).hexdigest() != HOST_SHA:
        raise ValueError("Invalid shader tool")
    with tempfile.TemporaryDirectory(dir=work, prefix="shaders-") as temp:
        folder = Path(temp)
        with (folder / "input.dat").open("xb") as source:
            source.write(b"CVS1" if vertex else b"CPS2")
            for record in programs:
                if vertex:
                    source.write(struct.pack("<I", len(record)))
                source.write(record)
        # Isolate the native decompiler. A rejected shader must not stop the port.
        with subprocess.Popen(
            [str(HOST)],
            cwd=folder,
            creationflags=CREATE,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        ) as process:
            try:
                deadline = time.monotonic() + 90
                while process.poll() is None:
                    checkpoint()
                    if time.monotonic() > deadline:
                        raise TimeoutError("Shader translation timed out")
                    time.sleep(0.03)
            finally:
                if process.poll() is None:
                    process.terminate()
                    process.wait()
            if process.returncode:
                raise ValueError("Shader conversion failed")
        with (folder / "output.dat").open("rb") as stream:
            return pack_sources(
                stream,
                len(programs) * (2 if vertex else 1),
                checkpoint,
                vertex,
                limit,
                space,
            )


def prepare(game, work, log, checkpoint):
    seed = b"WGS1"
    found = 0
    counts = [0, 0]
    scanned = False
    skipped = 0
    inventory = {}
    try:
        programs, pairs, found, skipped = collect(
            game / "content", checkpoint, inventory
        )
        scanned = True
        for vertex, batch in enumerate((programs, pairs)):
            if not batch:
                continue
            if sum(counts) >= MAX_RECORDS or len(seed) >= MAX_DATA:
                skipped += len(batch)
                continue
            try:
                part, counts[vertex] = translate(
                    batch,
                    work,
                    checkpoint,
                    bool(vertex),
                    MAX_RECORDS - sum(counts),
                    MAX_DATA - len(seed) + 4,
                )
                seed += part[4:]
            except InterruptedError:
                raise
            except (OSError, ValueError) as exc:
                skipped += len(batch)
                # The two stages are independent, keep every usable stage.
                log(
                    f"Shaders · {'VS' if vertex else 'PS'} · GPU runtime ({type(exc).__name__})"
                )
        if inventory:
            log(f"Shaders · SHARCFB {inventory['sharcfb']}")
        if found or inventory:
            log(
                f"Shaders · GFD {found} · PS {counts[0]} · VS {counts[1]} · SD +{len(seed)} B"
            )
        if skipped:
            log(f"Shaders · {skipped} / GPU runtime")
    except InterruptedError:
        raise
    except (OSError, ValueError) as exc:
        log(f"Shaders · GPU runtime ({type(exc).__name__})")
    # Keep the optional data in the NRO. An update never writes over a player's cache.
    (work / "coffee.wgs").write_bytes(seed)
    (work / "coffee.s").write_text(
        '.section .rodata.coffee,"a",%progbits\n.balign 8\n'
        ".global coffee_seed_start, coffee_seed_end\n.hidden coffee_seed_start, coffee_seed_end\n"
        'coffee_seed_start:\n.incbin "coffee.wgs"\ncoffee_seed_end:\n'
        '.section .note.GNU-stack,"",%progbits\n',
        encoding="ascii",
    )
    return {
        **inventory,
        **({"skipped": skipped} if skipped else {}),
        "scanned": scanned,
        "gfd": found,
        "pixel": counts[0],
        "vertex": counts[1],
        "bytes": len(seed),
    }
