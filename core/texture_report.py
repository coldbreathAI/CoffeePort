"""Keep bounded measurements of texture upload bursts, independent of faults."""

import re

_LEGACY = re.compile(
    r"\[dk\] upload staging: frame ([1-9][0-9]{0,19}) needs more than the "
    r"([1-9][0-9]{0,3}) MiB ring; a one-off ([1-9][0-9]{0,6}) KiB block"
)
_PAGE = re.compile(
    r"\[dk\] upload pool: frame ([1-9][0-9]{0,19}), creating page ([1-9][0-9]{0,9}), "
    r"([1-9][0-9]{0,6}) KiB"
)
_FAILED = re.compile(
    r"\[dk\] upload pool: frame ([1-9][0-9]{0,19}), allocation failed, ([0-9]{1,10}) KiB"
)
_SUBMITTED = re.compile(
    r"\[dk\] upload pool: frame ([1-9][0-9]{0,19}), ([1-9][0-9]{0,9}) slices, "
    r"([1-9][0-9]{0,19}) bytes, ([1-9][0-9]{0,9}) pages, ([0-9]{1,10}) reused"
)
# Drako3D DkResult, restricted to the error values known to the bundled SDK.
DRIVER_ABORT = re.compile(r"\[gpu\] driver abort result=([1-9])")
_MESSAGES = (
    ("", ""),
    ("Unspecified failure", "Fallo sin especificar"),
    ("Timeout", "Tiempo de espera agotado"),
    ("Out of memory", "Memoria insuficiente"),
    ("Operation not implemented", "Operación sin implementar"),
    ("Misaligned size", "Tamaño mal alineado"),
    ("Misaligned data", "Datos mal alineados"),
    ("Invalid input", "Entrada no válida"),
    ("Invalid flags", "Indicadores no válidos"),
    ("Invalid state", "Estado no válido"),
)


def record(out, line):
    if match := _LEGACY.fullmatch(line):
        frame, ring, kib = map(int, match.groups())
        # Older builds log only the first 20 allocation attempts. Never
        # interpret those attempts as total allocations or an allocation fault.
        if (out.get("frame"), out.get("ring")) != (frame, ring):
            out.update(frame=frame, ring=ring, attempts=0, kib=0)
        out["attempts"] += 1
        out["kib"] += kib
    elif match := _PAGE.fullmatch(line):
        frame, number, kib = map(int, match.groups())
        out["request"] = {"frame": frame, "number": number, "kib": kib}
    elif match := _FAILED.fullmatch(line):
        frame, kib = map(int, match.groups())
        out["failed"] = {"frame": frame, "kib": kib}
    elif match := _SUBMITTED.fullmatch(line):
        frame, slices, size, pages, reused = map(int, match.groups())
        if reused > pages or pages > slices or size < slices:
            return
        if out.get("request", {}).get("frame") == frame:
            out.pop("request")
        out["submitted"] = {
            "frame": frame,
            "slices": slices,
            "bytes": size,
            "pages": pages,
            "reused": reused,
        }


def fields(session, lang):
    def t(en, es):
        return es if lang == "es" else en

    out = session.get("texture_uploads") or {}
    result = (session.get("gpu") or {}).get("driver_abort")
    if type(result) is int and 0 < result < len(_MESSAGES):
        yield (
            t("Graphics driver abort", "Cierre del controlador gráfico"),
            f"DkResult {result} · " + t(*_MESSAGES[result]),
        )
    if out.get("attempts"):
        yield (
            t("Texture upload overflow", "Carga de texturas por encima de la reserva"),
            t(
                f"Frame {out['frame']} · {out['ring']} MiB buffer · at least {out['attempts']} extra requests ({out['kib']} KiB recorded)",
                f"Fotograma {out['frame']} · reserva de {out['ring']} MiB · al menos {out['attempts']} peticiones adicionales ({out['kib']} KiB registrados)",
            ),
        )
    if item := out.get("submitted"):
        yield (
            t(
                "Extra texture uploads submitted",
                "Cargas adicionales de texturas enviadas",
            ),
            t(
                f"Frame {item['frame']} · {item['bytes']} bytes in {item['slices']} transfers · {item['pages']} pages, {item['reused']} reused",
                f"Fotograma {item['frame']} · {item['bytes']} bytes en {item['slices']} transferencias · {item['pages']} bloques · reutilizados {item['reused']}",
            ),
        )
    if item := out.get("request"):
        yield (
            t("Last upload page requested", "Último bloque solicitado para texturas"),
            t(
                f"Frame {item['frame']} · page {item['number']} · {item['kib']} KiB",
                f"Fotograma {item['frame']} · bloque {item['number']} · {item['kib']} KiB",
            ),
        )
    if item := out.get("failed"):
        yield (
            t("Upload allocation failed", "Falló la reserva para texturas"),
            t("Frame ", "Fotograma ") + f"{item['frame']} · {item['kib']} KiB",
        )
