"""Self-contained reports. No executable code or remotely loaded assets."""

from html import escape

from core.locales import spanish

_STYLE = """
*{box-sizing:border-box}body{margin:0;background:#f3f5f8;color:#182230;font:15px/1.5 "Segoe UI",sans-serif}main{max-width:1220px;margin:auto;padding:36px 4vw}header,.row,.tiles{display:flex;align-items:center;gap:14px;flex-wrap:wrap}header{justify-content:space-between;font-size:14px;font-weight:600}b.brand{color:#1960bf;font-size:20px}a{color:#1454a4}h1{font-size:clamp(28px,4vw,40px);margin:28px 0 4px;line-height:1.15;letter-spacing:-.03em}p{margin:9px 0;color:#526174;max-width:95ch}.tiles{margin:24px 0}.tiles div{flex:1;min-width:145px;background:#fff;border:1px solid #dfe4eb;border-radius:13px;padding:14px 20px;color:#516173}.tiles b{display:block;color:#154c94;font-size:28px}section{border:1px solid #dfe4eb;background:white;border-radius:14px;margin:18px 0;padding:20px;overflow:auto}h2{font-size:19px;margin:0 0 8px}table{width:100%;border-collapse:collapse;font-size:14px}td,th{padding:9px 8px;text-align:left;border-bottom:1px solid #e8ebf0;vertical-align:top;overflow-wrap:anywhere}th{color:#526174;background:#f6f8fb}td:first-child{min-width:125px}code{font:13px/1.4 Consolas,monospace;overflow-wrap:anywhere}small{display:block;font-size:12px;color:#526174}summary{cursor:pointer;padding:12px 0;font-weight:600}details{margin-top:5px;border-top:1px solid #e7eaf0}details[open] summary{color:#1454a4}.alert{border-left:4px solid #c67522}.ok{color:#116946}.bad{color:#994412}footer{margin:22px 0;font-size:13px;color:#566578}tr:hover{background:#f5f9ff}
"""


def render(result, lang):
    def t(en, es):
        return es if lang == "es" else en

    def h(s):
        return escape(str(s), quote=True)

    def table(headers, body):
        return (
            "<table><thead><tr>"
            + "".join("<th>" + h(a) + "</th>" for a in headers)
            + "</tr></thead><tbody>"
            + "".join(
                "<tr>" + "".join("<td>" + cell + "</td>" for cell in line) + "</tr>"
                for line in body
            )
            + "</tbody></table>"
        )

    def fold(title, content):
        return f"<details><summary>{h(title)}</summary>{content}</details>"

    labels = {
        "pending": ("Pending", spanish("reports", "census_report.pending")),
        "zlib_host": (
            "Host allocator. No guest error strings. Check the target ABI.",
            spanish("reports", "census_report.host_allocator_no_guest_error"),
        ),
        "limited_body": (
            "Limited behavior, verify for this title",
            spanish("reports", "census_report.limited_behavior_verify_for_title"),
        ),
        "diagnostic": (
            "Build diagnostic",
            spanish("reports", "census_report.build_diagnostic"),
        ),
        "partial": ("Partial", spanish("reports", "census_report.partial")),
        "implemented": ("Implemented", spanish("reports", "census_report.implemented")),
        "tested": ("Tested on PC", spanish("reports", "census_report.tested_pc")),
        "provisional": ("Provisional", "Provisional"),
        "game_rpl": ("Game RPL", spanish("reports", "census_report.game_rpl")),
        "cafe": ("Cafe OS", "Cafe OS"),
        "unknown": ("Uncertain", spanish("reports", "census_report.uncertain")),
        "declaration": ("Declared", spanish("reports", "census_report.declared")),
        "relocation": (
            "Binary reference",
            spanish("reports", "census_report.binary_reference"),
        ),
        "manifest": ("Saved import", spanish("reports", "census_report.saved_import")),
        "section": (
            "Indirect section reference",
            spanish("reports", "census_report.indirect_section_reference"),
        ),
        "archive": (
            "ARM64 reference",
            spanish("reports", "census_report.arm64_reference"),
        ),
        "prior_missing": (
            "Previously missing",
            spanish("reports", "census_report.previously_missing"),
        ),
        "uncertain": ("Uncertain", spanish("reports", "census_report.uncertain")),
        "lookup_hit": (
            "Dynamic lookup resolved",
            spanish("reports", "census_report.dynamic_lookup_resolved"),
        ),
        "lookup_miss": (
            "Dynamic lookup missed",
            spanish("reports", "census_report.dynamic_lookup_missed"),
        ),
        "call": ("Call observed", spanish("reports", "census_report.call_observed")),
        "call_unimplemented": (
            "Unimplemented call observed",
            spanish("reports", "census_report.unimplemented_call_observed"),
        ),
        "offline": ("Offline only", spanish("reports", "census_report.offline_only")),
        "unavailable_system": (
            "Raw hardware and system installation services are unavailable.",
            spanish("reports", "census_report.unavailable_system"),
        ),
        "compression": (
            "LZMA and LZMA2 can decode up to 32 streams at once. Each dictionary must fit in guest memory.",
            spanish("reports", "census_report.compression"),
        ),
        "compression_encode": (
            "LZMA and LZMA2 encoding uses one thread. The engine allows up to 32 open encoders and dictionaries up to 128 MiB.",
            spanish("reports", "census_report.compression_encode"),
        ),
        "compression_finder": (
            "LZMA supports up to 32 match finders. Each can search up to 128 MiB of previous input.",
            spanish("reports", "census_report.compression_finder"),
        ),
        "daemons": (
            "The game can pause and resume local services. Pauses can overlap. Resuming a service cannot restore a network connection.",
            spanish("reports", "census_report.daemons"),
        ),
        "keyboard_queue": (
            "The character queue supports direct 16-bit text in its default mode. Regional composition is unavailable.",
            spanish("reports", "census_report.keyboard_queue"),
        ),
        "socket_pool": (
            "Socket buffers are registered locally. The offline session uses no packet memory and sends no traffic.",
            spanish("reports", "census_report.socket_pool"),
        ),
        "foreground_keyboard": (
            "Keyboard input is available on channel 0 while the game is in the foreground. Text input uses a basic US layout.",
            spanish("reports", "census_report.foreground_keyboard"),
        ),
        "registers": (
            "The engine can resume a context or coroutine at a validated entry point or a saved return point that is still active.",
            spanish("reports", "census_report.registers"),
        ),
        "local_diary": (
            "The diary covers this session for the local player. Event and log history are unavailable.",
            spanish("reports", "census_report.local_diary"),
        ),
        "monitor_cycles": (
            "The monitor counts selected translated operations and estimates cycles. Hardware cache and bus events are unavailable.",
            spanish("reports", "census_report.monitor_cycles"),
        ),
        "graphics_local": (
            "GX2 tracks stalled frame swaps and applies the game's wait settings. It cannot reset the physical GPU.",
            spanish("reports", "census_report.graphics_local"),
        ),
        "graphics_timestamps": (
            "GX2 delivers timestamp callbacks when the game synchronizes with the renderer. The queue holds up to 4,096 events.",
            spanish("reports", "census_report.graphics_timestamps"),
        ),
        "graphics_scan": (
            "The game can use its configured TV and GamePad buffers. The renderer does not rotate through physical scan buffers.",
            spanish("reports", "census_report.graphics_scan"),
        ),
        "graphics_gamma": (
            "The secondary gamma value is available only after the game submits a secondary image. The renderer presents the primary image.",
            spanish("reports", "census_report.graphics_gamma"),
        ),
        "graphics_capture": (
            "GX2 reports frame and memory events to the game's debug client. The client cannot capture the raw PM4 command stream.",
            spanish("reports", "census_report.graphics_capture"),
        ),
        "profiling": (
            "Software markers are recorded locally. Hardware counters are unavailable.",
            spanish("reports", "census_report.profiling"),
        ),
        "graphics_state": (
            "The renderer tracks these settings in single-sample mode.",
            spanish("reports", "census_report.graphics_state"),
        ),
        "fixed_memory": (
            "The runtime has fixed mappings and no dynamic code generation.",
            spanish("reports", "census_report.fixed_memory"),
        ),
        "foreground_only": (
            "The session cannot open system overlays or launch Wii mode.",
            spanish("reports", "census_report.foreground_only"),
        ),
        "restricted_filesystem": (
            "This operation is unavailable on the isolated filesystem.",
            spanish("reports", "census_report.restricted_filesystem"),
        ),
        "isolated_saves": (
            "Saves from other titles appear as missing.",
            spanish("reports", "census_report.isolated_saves"),
        ),
        "shared_audio": (
            "Uses the shared AX or MIX renderer. Output depends on the selected audio device.",
            spanish("reports", "census_report.shared_audio"),
        ),
        "acp_unavailable": (
            "This system operation returns ACP_RESULT_UNSUPPORTED.",
            spanish("reports", "census_report.acp_unavailable"),
        ),
        "mii_unsupported": (
            "Mii conversion returns ACP_RESULT_UNSUPPORTED.",
            spanish("reports", "census_report.mii_unsupported"),
        ),
        "stream_registers": (
            (
                "Point, line and triangle lists can export float32 and 8-bit attributes across instances, "
                "up to 65,536 vertices in total. Shader arithmetic, branching, geometry and primitive restart are unsupported."
            ),
            spanish("reports", "census_report.stream_registers"),
        ),
        "unused_allocator": (
            "WPAD ignores the legacy allocator.",
            spanish("reports", "census_report.unused_allocator"),
        ),
        "capture_preference": (
            "Stores the local permission setting. Screen capture is unavailable.",
            spanish("reports", "census_report.capture_preference"),
        ),
        "stereo_mix": (
            "Mono or stereo on the TV and first GamePad only.",
            spanish("reports", "census_report.stereo_mix"),
        ),
        "host_mix_budget": (
            "Estimates CPU load from the host mixing time per 3 ms frame.",
            spanish("reports", "census_report.host_mix_budget"),
        ),
        "disconnected": (
            "Disconnected",
            spanish("reports", "census_report.disconnected"),
        ),
        "local_identity": (
            "Local profile",
            spanish("reports", "census_report.local_profile"),
        ),
        "data_slot": ("Data slot", spanish("reports", "census_report.data_slot")),
        "replaced_rpl": (
            "RPL replaced by engine",
            spanish("reports", "census_report.rpl_replaced_by_engine"),
        ),
        "reference_kind_conflict": (
            "wut type differs",
            spanish("reports", "census_report.wut_type_differs"),
        ),
        "guest_export": (
            "Exported by game",
            spanish("reports", "census_report.exported_by_game"),
        ),
        "guest_unverified": (
            "Export unverified",
            spanish("reports", "census_report.export_unverified"),
        ),
        "observed_failure": (
            "Observed in a log",
            spanish("reports", "census_report.observed_log"),
        ),
        "alias_mismatch": (
            "Spelling mismatch",
            spanish("reports", "census_report.spelling_mismatch"),
        ),
        "internal": (
            "Internal function",
            spanish("reports", "census_report.internal_function"),
        ),
        "link": ("Linker", spanish("reports", "census_report.linker")),
        "registration": (
            "Registration",
            spanish("reports", "census_report.registration"),
        ),
        "indirect_branch": (
            "Indirect branch, cause unknown",
            spanish("reports", "census_report.indirect_branch_cause_unknown"),
        ),
        "guest_loader": (
            "Guest library loader",
            spanish("reports", "census_report.guest_library_loader"),
        ),
        "saved_metadata": (
            "Binary unavailable or changed. Saved metadata used.",
            spanish("reports", "census_report.binary_unavailable_or_changed_saved"),
        ),
        "invalid_project": (
            "Invalid project",
            spanish("reports", "census_report.invalid_project"),
        ),
        "bad_diagnostic": (
            "Invalid diagnostic",
            spanish("reports", "census_report.invalid_diagnostic"),
        ),
        "partial_history": (
            "Session history incomplete",
            spanish("reports", "census_report.session_history_incomplete"),
        ),
        "ambiguous_log": (
            "Unassigned log",
            spanish("reports", "census_report.unassigned_log"),
        ),
        "data": ("Data", spanish("reports", "census_report.data")),
        "function": ("Function", spanish("reports", "census_report.function")),
    }

    def word(s):
        return h(t(*labels[s]) if s in labels else s)

    s = result["summary"]
    title = t(
        "Wii U compatibility", spanish("reports", "census_report.wii_u_compatibility")
    )
    a = [
        f'<!doctype html><html lang="{lang}"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><meta http-equiv="Content-Security-Policy" content="default-src &#39;none&#39;; style-src &#39;unsafe-inline&#39;"><title>CoffeePort · {title}</title><style>{_STYLE}</style><main>',
        spanish("reports", "census_report.coffeeport", h(result["coffeeport"])),
        f"<h1>{title}</h1>",
        f"<p>{t('Automatic engine', spanish('reports', 'census_report.automatic_engine'))} {h(result['engine'])} · wut {h(result['wut'])} · "
        + t(
            "Local analysis of RPX, RPL and saved logs.",
            spanish("reports", "census_report.local_analysis_rpx_rpl_saved"),
        )
        + "</p>",
        '<div class="tiles">',
    ]
    for number, caption in [
        (s["titles"], t("Titles", spanish("reports", "census_report.titles"))),
        (
            s["functions"],
            t(
                "Distinct functions",
                spanish("reports", "census_report.distinct_functions"),
            ),
        ),
        (
            s["data"],
            t("Data symbols", spanish("reports", "census_report.data_symbols")),
        ),
        (
            len(s["blockers"]),
            t(
                "Confirmed blockers",
                spanish("reports", "census_report.confirmed_blockers"),
            ),
        ),
    ]:
        a.append(f"<div><b>{number}</b>{caption}</div>")
    a.append(
        "</div><p>"
        + t(
            "Counts use distinct titles with evidence of a reference. A declaration alone does not block a port. A lookup does not prove a call. No blockers does not guarantee playability.",
            spanish("reports", "census_report.counts_use_distinct_titles_with"),
        )
        + "</p>"
    )
    if result["warnings"]:
        a.append(
            '<section class="alert"><h2>'
            + t("Partial scan", spanish("reports", "census_report.partial_scan"))
            + "</h2>"
            + "".join(
                "<p>"
                + h(w.get("title_id", ""))
                + " "
                + h(w.get("module", ""))
                + " · "
                + word(w["reason"])
                + "</p>"
                for w in result["warnings"]
            )
            + "</section>"
        )
    if s["blockers"]:
        a.append(
            '<section class="alert"><h2>'
            + t(
                "Confirmed blockers",
                spanish("reports", "census_report.confirmed_blockers"),
            )
            + "</h2>"
            + table(
                [
                    "ID",
                    t("Requester", spanish("reports", "census_report.requester")),
                    t(
                        "Provider or stage",
                        spanish("reports", "census_report.provider_or_stage"),
                    ),
                    t("Symbol", spanish("reports", "census_report.symbol")),
                ],
                (
                    [
                        h(b["title_id"]),
                        h(b["requester"]),
                        word(b["stage"]) + " " + h(b["module"]),
                        h(b["name"]),
                    ]
                    for b in s["blockers"]
                ),
            )
            + "</section>"
        )
    a.append(
        "<section><h2>"
        + t("System modules", spanish("reports", "census_report.system_modules"))
        + "</h2>"
    )
    a.append(
        table(
            [
                t("Module", spanish("reports", "census_report.module")),
                t("Symbols", spanish("reports", "census_report.symbols")),
                t("Titles", spanish("reports", "census_report.titles")),
                t(
                    "Pending or provisional · titles",
                    spanish("reports", "census_report.pending_or_provisional_titles"),
                ),
                t("Blocked titles", spanish("reports", "census_report.blocked_titles")),
            ],
            (
                [
                    h(m[k])
                    for k in ("module", "symbols", "titles", "affected", "blocked")
                ]
                for m in s["modules"]
            ),
        )
    )
    grouped = [r for r in s["shared"] if len(r["titles"]) > 1]
    if grouped:
        a.append(
            fold(
                t("Shared symbols", spanish("reports", "census_report.shared_symbols"))
                + f" · {len(grouped)}",
                table(
                    [
                        t("Module", spanish("reports", "census_report.module")),
                        t("Name", spanish("reports", "census_report.name")),
                        t("Type", spanish("reports", "census_report.type")),
                        "ID",
                    ],
                    (
                        [
                            h(r["module"]),
                            h(r["name"]),
                            word(r["kind"]),
                            h(", ".join(r["titles"])),
                        ]
                        for r in grouped
                    ),
                ),
            )
        )
    a.append(
        "</section><h2>"
        + t("By executable", spanish("reports", "census_report.by_executable"))
        + "</h2>"
    )
    a.append(
        "<p>"
        + t(
            "Implemented means registered by this engine. Only tests linked to the symbol earn a tested label. Signatures from wut still need ABI verification. Device and network features may be limited.",
            spanish("reports", "census_report.implemented_means_registered_by_engine"),
        )
        + "</p>"
    )

    def cells(r):
        ref = r["reference"]
        test = r.get("test") or r.get("policy_test", "")
        sig = ref.get("signature") or t(
            "Signature pending", spanish("reports", "census_report.signature_pending")
        )
        detail = h(r["name"]) + "<small>" + word(r["kind"]) + "</small>"
        provider = word(r["provider"]) + "<small>" + h(r["library"]) + "</small>"
        evidence = " · ".join(map(word, r["evidence"]))
        support = (
            word(r["support"])
            + "<small>"
            + " · ".join(map(word, r["notes"]))
            + "</small>"
        )
        if test:
            support += "<small>" + h(test) + "</small>"
        return [
            f"<code>{detail}</code>",
            provider,
            evidence,
            support,
            f"<code>{h(sig)}</code><small>{h(ref.get('header', ref.get('source', '')))}</small>",
        ]

    for item in result["titles"]:
        rows = item["symbols"]
        a.append(
            "<section><h2>"
            + h(item["title"])
            + "</h2><p>"
            + h(item["title_id"])
            + " · v"
            + h(item["version"])
            + " · "
            + h(item["executable"])
            + "</p><small>SHA-256 · "
            + h(item["sha256"])
            + "</small>"
        )
        a.append(
            "<p>"
            + t(
                "Earlier missing symbols",
                spanish("reports", "census_report.earlier_missing_symbols"),
            )
            + f" · {item['previous_missing']}　"
            + t("Saved sessions", spanish("reports", "census_report.saved_sessions"))
            + f" · {item['sessions']}</p>"
        )
        for issue in item["issues"]:
            a.append("<p>" + word(issue["stage"]) + " · " + h(issue["name"]) + "</p>")
        categories = [
            (
                "Attention",
                spanish("reports", "census_report.attention"),
                lambda r: (
                    r["blocking"]
                    or "observed_failure" in r["notes"]
                    or (r["active"] and r["support"] in ("pending", "provisional"))
                ),
            ),
            (
                "Dynamic lookups and calls",
                spanish("reports", "census_report.dynamic_lookups_calls"),
                lambda r: r.get("sessions"),
            ),
            (
                "Prior missing imports",
                spanish("reports", "census_report.prior_missing_imports"),
                lambda r: "prior_missing" in r["evidence"],
            ),
            (
                "Active references",
                spanish("reports", "census_report.active_references"),
                lambda r: r["active"],
            ),
            (
                "Declarations and indirect evidence",
                spanish("reports", "census_report.declarations_indirect_evidence"),
                lambda r: not r["active"] and not r["substituted"],
            ),
            (
                "Replaced libraries",
                spanish("reports", "census_report.replaced_libraries"),
                lambda r: r["substituted"],
            ),
        ]
        for m in item["modules"]:
            selected = [r for r in rows if r["requester"] == m["name"]]
            a.append("<h3>" + h(m["name"]) + "</h3>")
            for en, es, match in categories:
                chosen = [r for r in selected if match(r)]
                if chosen:
                    a.append(
                        fold(
                            t(en, es) + f" · {len(chosen)}",
                            table(
                                [
                                    t(
                                        "Symbol",
                                        spanish("reports", "census_report.symbol"),
                                    ),
                                    t(
                                        "Provider",
                                        spanish("reports", "census_report.provider"),
                                    ),
                                    t(
                                        "Evidence",
                                        spanish("reports", "census_report.evidence"),
                                    ),
                                    t(
                                        "Support",
                                        spanish("reports", "census_report.support"),
                                    ),
                                    t(
                                        "Reference",
                                        spanish("reports", "census_report.reference"),
                                    ),
                                ],
                                (cells(r) for r in chosen),
                            ),
                        )
                    )
        a.append("</section>")
    a.append(
        "<footer>devkitPro/wut · " + h(result["wut_commit"]) + "</footer></main></html>"
    )
    return "".join(a)
