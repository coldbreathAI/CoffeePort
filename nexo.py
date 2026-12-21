"""CoffeePort desktop and command-line interfaces."""

import argparse
import sys
import traceback
from pathlib import Path


def main(args):
    if args and args[0] == "--worker":
        from core.translate import generate

        src, dest, tid, sha = args[1:]
        try:
            generate(Path(src), Path(dest), tid, sha)
        except (Exception, SystemExit):  # noqa: BLE001 - isolated translator worker, also used without a console
            trace = traceback.format_exc()
            if sys.stderr:
                print(trace, file=sys.stderr)
            Path(dest).parent.joinpath("error.txt").write_text(trace, encoding="utf-8")
            return 1
        return 0
    if not any(x.startswith("--") or x == "-h" for x in args):
        from gui import run

        run(args)
        return 0
    from core.identity import port_identity
    from core.locales import spanish
    from core.pipeline import DEFAULT_OUTPUT
    from core.presentation import missing_note, readable, short_progress, tr
    from core.tasks import run_task

    parser = argparse.ArgumentParser(
        description="CoffeePort · Local Wii U to Switch 2 build tools"
    )
    parser.add_argument("paths", nargs="+", type=Path)
    parser.add_argument("--output", type=Path, default=DEFAULT_OUTPUT)
    parser.add_argument(
        "--mode",
        choices=(
            "census",
            "prepare",
            "c",
            "arm64",
            "wud",
            "port",
            "logs",
            "repair",
            "rebuild",
        ),
        default="port",
    )
    parser.add_argument("--log", type=Path)
    parser.add_argument("--language", choices=("en", "es"), default="en")
    parser.add_argument("--game", type=Path)
    parser.add_argument(
        "--author", default="", help="Port author shown in the console menu"
    )
    parser.add_argument(
        "--version", default="", help="Port display version, up to 15 characters"
    )
    ns = parser.parse_args(args)

    def say(en, es):
        return tr(ns.language, en, es)

    if ns.log and any(
        path.resolve() == ns.log.resolve() or path.resolve() in ns.log.resolve().parents
        for path in ns.paths + ([ns.game] if ns.game else [])
    ):
        if sys.stderr:
            print(
                say(
                    "Keep the log outside all inputs.",
                    spanish("desktop", "log_outside_inputs"),
                ),
                file=sys.stderr,
            )
        return 1
    out = ns.log.open("w", encoding="utf-8") if ns.log else None

    def log(s):
        if out:
            print(s, file=out, flush=True)
        if sys.stdout:
            print(s, flush=True)

    status = 0
    last = None

    def progress(msg):
        nonlocal last
        text = msg if ns.language == "es" else short_progress(msg, ns.language)
        if text != last:
            log(text)
            last = text

    if ns.mode == "census":
        if len(ns.paths) != 1:
            parser.error("Choose one CoffeePort workspace for --mode census.")
        ns.output = ns.paths[0].resolve()
        if not (ns.output / "Proyectos").is_dir():
            parser.error("Choose a CoffeePort workspace containing Proyectos.")
        if ns.game:
            ns.game = ns.game.resolve()
    batch = (
        [tuple(ns.paths)]
        if ns.mode in ("logs", "repair") and len(ns.paths) > 1
        else ns.paths
    )
    try:
        for path in batch:
            try:
                with port_identity(ns.author, ns.version, ns.language):
                    results = run_task(
                        path,
                        ns.output.resolve(),
                        ns.mode,
                        progress,
                        lambda: False,
                        ns.language,
                        ns.game,
                    )
                for item in results:
                    log(
                        say("Result", spanish("desktop", "result"))
                        + " · "
                        + str(item.get("report", item.get("path", "")))
                    )
                    if item["kind"] == "game":
                        info = item["data"]
                        delivery = info.get("port", {})
                        built = info.get("translation", {})
                        if ns.mode in ("port", "rebuild"):
                            if info.get("kind") == "homebrew" and not delivery:
                                status = status or 2
                                log(
                                    say(
                                        "WUHB inspected. This format supports analysis only. No NRO was created.",
                                        spanish("desktop", "wuhb_inspection_only"),
                                    )
                                )
                            elif delivery.get("status") == "ready":
                                log(
                                    say("Installation", spanish("desktop", "installation"))
                                    + " · "
                                    + delivery["zip"]
                                )
                                log(
                                    say("Update", spanish("desktop", "update"))
                                    + " · "
                                    + delivery["update_zip"]
                                )
                            else:
                                status = (
                                    1
                                    if status == 1
                                    or delivery.get("status") != "pending"
                                    else 2
                                )
                                log(
                                    missing_note(info, ns.language)
                                    if delivery.get("issue") == "missing_imports"
                                    else readable(
                                        delivery.get("message", ""), ns.language
                                    )
                                )
                        elif (
                            ns.mode in ("arm64", "c")
                            and info["kind"] not in ("dlc", "update")
                            and (
                                not built
                                or (ns.mode == "arm64" and not built.get("arm64"))
                            )
                        ):
                            status = status or 2
                    for state in item.get("checks", []):
                        log(
                            state["status"]
                            + " "
                            + state.get("update", state.get("full", ""))
                        )
                        if state.get("detail"):
                            log(readable(state["detail"], ns.language))
                        if ns.mode == "repair" and (
                            state["status"]
                            not in ("rebuilt", "verified", "observed", "clear")
                            or state.get("other")
                        ):
                            status = status or 2
            except (OSError, ValueError, RuntimeError, KeyError) as exc:
                log("Error · " + readable(exc, ns.language))
                status = 1
    finally:
        if out:
            out.close()
    return status


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
