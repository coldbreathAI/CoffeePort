"""Workflow used by the desktop and command line."""

import secrets
from pathlib import Path

from core.locales import spanish

from . import knowledge, pipeline, portable, review
from .build import read
from .presentation import make_report


def damaged_result(message):
    return any(
        s in message
        for s in (
            spanish("diagnostics", "tasks.code_changed"),
            spanish("diagnostics", "tasks.library_changed"),
            spanish("diagnostics", "tasks.package_changed"),
            spanish("diagnostics", "tasks.folder_conflict"),
            spanish("diagnostics", "tasks.conversion_changed"),
        )
    )


def run_task(source, output, mode, log, cancelled, lang="en", game=None):
    if mode == "census":
        from . import census

        return [census.run(output, game, lang, log, cancelled)]
    if mode == "tools":
        portable.verify()
        count = 0
        for kit, profile in review.ports.engines(strict=True):
            review.ports.verify_kit(kit, profile)
            count += 1
        knowledge.validate_release()
        return [{"kind": "tools", "count": count}]
    if mode in ("repair", "logs"):
        from .session_report import analyze

        if (
            isinstance(source, Path)
            and source.name == "Informe.html"
            and source.parent.parent.resolve() == (output / "Sesiones").resolve()
            and source.resolve() == source
        ):
            report = source
        else:
            report = analyze(source, output, log, cancelled)
        states = review.repair(
            report, output, log, cancelled, source=game, apply=mode == "repair"
        )
        return [
            {
                "kind": "logs",
                "path": report,
                "report": make_report(report, lang),
                "checks": states,
            }
        ]
    if mode == "rebuild":
        paths = pipeline.process(
            source, output, "port", log, cancelled, revision=secrets.token_hex(6)
        )
    else:
        try:
            paths = pipeline.process(source, output, mode, log, cancelled)
        except RuntimeError as exc:
            if mode != "port" or not damaged_result(str(exc)):
                raise
            log(spanish("diagnostics", "tasks.review"))
            paths = pipeline.process(
                source, output, "port", log, cancelled, revision=secrets.token_hex(6)
            )
        else:
            if (
                mode == "port"
                and len(paths) == 1
                and paths[0].suffix.casefold() == ".html"
            ):
                previous = read(paths[0].with_name("manifest.json")).get("port", {})
                if previous.get("status") == "error" and damaged_result(
                    previous.get("message", "")
                ):
                    log(spanish("diagnostics", "tasks.reviewing"))
                    paths = pipeline.process(
                        source,
                        output,
                        "port",
                        log,
                        cancelled,
                        revision=secrets.token_hex(6),
                    )
    result = []
    for path in paths:
        if path.suffix.casefold() == ".html":
            data = read(path.with_name("manifest.json"))
            result.append(
                {
                    "kind": "game",
                    "path": path,
                    "data": data,
                    "report": make_report(path, lang),
                }
            )
        else:
            result.append({"kind": "file", "path": Path(path)})
    return result
