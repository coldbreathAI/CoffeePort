"""Build the small geometry stage used to expand GX2 rectangle lists."""

import hashlib
import struct
import subprocess
import tempfile
from pathlib import Path


def source(slots):
    if not 0 <= slots <= 31:
        raise ValueError("Invalid rectangle interpolator count")
    lines = [
        "#version 460",
        "layout(triangles) in;",
        "layout(triangle_strip, max_vertices=4) out;",
        "layout(std140,binding=0) uniform RectControl { uint flatMask; uint provoking; };",
    ]
    for i in range(slots):
        lines += [
            f"layout(location={i}) in vec4 a{i}[];",
            f"layout(location={i}) out vec4 b{i};",
        ]
    # Find the right angle in screen space, independent of the order in
    # which the guest specified the corners. Keep the two ends of the
    # diagonal together so the second triangle shares the correct edge.
    lines.append("""
void main() {
    vec4 p = gl_in[0].gl_Position;
    vec4 q = gl_in[1].gl_Position;
    vec4 r = gl_in[2].gl_Position;
    if (p.w == 0.0 || q.w == 0.0 || r.w == 0.0) return;
    vec2 ab = q.xy/q.w - p.xy/p.w;
    vec2 ac = r.xy/r.w - p.xy/p.w;
    vec2 bc = r.xy/r.w - q.xy/q.w;
    float x = abs(dot(ab,ac)), y = abs(dot(-ab,bc)), z = abs(dot(ac,bc));
    int origin = (x <= y && x <= z) ? 0 : (y <= z ? 1 : 2);
    int left = (origin+1)%3, right = (origin+2)%3;
    // Reciprocal w, depth and perspective-correct attributes divided by w
    // are affine after projection. Complete their planes in screen space.
    vec4 a = gl_in[left].gl_Position, b = gl_in[right].gl_Position;
    vec4 o = gl_in[origin].gl_Position;
    float invW = 1.0/a.w + 1.0/b.w - 1.0/o.w;
    if (invW == 0.0) return;
    vec4 fourth = vec4(a.xyz/a.w + b.xyz/b.w - o.xyz/o.w, 1.0) / invW;
    for (int k=0; k<4; ++k) {
        int corner = (origin+k)%3;
        gl_Position = k==3 ? fourth : gl_in[corner].gl_Position;
""")
    for i in range(slots):
        lines.append(
            f"        b{i} = (flatMask & (1u<<{i})) != 0u ? a{i}[provoking] : "
            f"(k==3 ? (a{i}[left]/a.w + a{i}[right]/b.w - a{i}[origin]/o.w)"
            f" / invW : a{i}[corner]);"
        )
    lines += ["        EmitVertex();", "    }", "    EndPrimitive();", "}"]
    return "\n".join(lines) + "\n"


def prepare(build, tool):
    header = build / "coffee_rectangles.inc"
    if not tool.is_file():
        raise FileNotFoundError("The rectangle stage requires uam2")
    marker = (
        "// "
        + hashlib.sha256(Path(__file__).read_bytes() + tool.read_bytes()).hexdigest()
    )
    if header.is_file() and header.read_text("ascii").startswith(marker + "\n"):
        return header
    data = [marker, "namespace rect_programs {"]
    with tempfile.TemporaryDirectory(dir=build) as temp:
        path = Path(temp)
        src = path / "rect.geom"
        out = path / "rect.dksh"
        for slots in range(32):
            src.write_text(source(slots), encoding="ascii")
            subprocess.run([tool, "-s", "geom", "-o", out, src], check=True, timeout=30)
            blob = out.read_bytes()
            if (
                len(blob) < 512
                or len(blob) % 256
                or blob[:4] != b"DKSH"
                or struct.unpack_from("<I", blob, 24)[0] != 2
                or struct.unpack_from("<I", blob, 256)[0] & 0x3FFF != 0x1081
            ):
                raise ValueError(f"Bad geometry program for {slots} interpolators")
            data.append(
                f"alignas(16) static constexpr unsigned char rect{slots}[] = {{"
            )
            for i in range(0, len(blob), 32):
                data.append(",".join(map(str, blob[i : i + 32])) + ",")
            data.append("};")
        data.append("struct Module { const unsigned char* data; unsigned size; };")
        data.append("static constexpr Module slots[] = {")
        data.extend(f"{{rect{i},sizeof(rect{i})}}," for i in range(32))
        data += ["};", "}"]
        built = path / header.name
        built.write_text("\n".join(data) + "\n", encoding="ascii")
        built.replace(header)
    return header
