"""Self-contained reports. No executable code or remotely loaded assets."""

from html import escape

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
        "pending": ("Pending", "Pendiente"),
        "zlib_host": (
            "Host allocator. No guest error strings. Check the target ABI.",
            "Asignación del motor sin cadenas de error del juego. Verificar la interfaz de la edición.",
        ),
        "limited_body": (
            "Limited behavior, verify for this title",
            "Comportamiento limitado, verificar en el juego",
        ),
        "diagnostic": ("Build diagnostic", "Diagnóstico de compilación"),
        "partial": ("Partial", "Parcial"),
        "implemented": ("Implemented", "Implementado"),
        "tested": ("Tested on PC", "Probado en PC"),
        "provisional": ("Provisional", "Provisional"),
        "game_rpl": ("Game RPL", "RPL del juego"),
        "cafe": ("Cafe OS", "Cafe OS"),
        "unknown": ("Uncertain", "Incierto"),
        "declaration": ("Declared", "Declaración"),
        "relocation": ("Binary reference", "Referencia en el binario"),
        "manifest": ("Saved import", "Importación guardada"),
        "section": ("Indirect section reference", "Referencia indirecta a una sección"),
        "archive": ("ARM64 reference", "Referencia ARM64"),
        "prior_missing": ("Previously missing", "Faltaba antes"),
        "uncertain": ("Uncertain", "Incierto"),
        "lookup_hit": ("Dynamic lookup resolved", "Petición dinámica resuelta"),
        "lookup_miss": ("Dynamic lookup missed", "Petición dinámica fallida"),
        "call": ("Call observed", "Llamada observada"),
        "call_unimplemented": (
            "Unimplemented call observed",
            "Llamada sin implementar observada",
        ),
        "offline": ("Offline only", "Solo sin conexión"),
        "disconnected": ("Disconnected", "Desconectado"),
        "local_identity": ("Local profile", "Perfil local"),
        "data_slot": ("Data slot", "Espacio reservado"),
        "replaced_rpl": ("RPL replaced by engine", "El motor sustituye esta RPL"),
        "reference_kind_conflict": ("wut type differs", "El tipo difiere de wut"),
        "guest_export": ("Exported by game", "Exportado por el juego"),
        "guest_unverified": ("Export unverified", "Exportación sin verificar"),
        "observed_failure": ("Observed in a log", "Fallo observado en un registro"),
        "alias_mismatch": ("Spelling mismatch", "Discrepancia de nombres"),
        "internal": ("Internal function", "Función interna"),
        "link": ("Linker", "Enlazador"),
        "registration": ("Registration", "Registro de servicios"),
        "indirect_branch": (
            "Indirect branch, cause unknown",
            "Salto indirecto de causa incierta",
        ),
        "guest_loader": ("Guest library loader", "Cargador de bibliotecas del juego"),
        "saved_metadata": (
            "Binary unavailable or changed. Saved metadata used.",
            "Binario ausente o modificado. Se usaron metadatos guardados.",
        ),
        "invalid_project": ("Invalid project", "Proyecto inválido"),
        "bad_diagnostic": ("Invalid diagnostic", "Diagnóstico inválido"),
        "partial_history": (
            "Session history incomplete",
            "Historial de sesiones parcial",
        ),
        "ambiguous_log": ("Unassigned log", "Registro sin asociar"),
        "data": ("Data", "Dato"),
        "function": ("Function", "Función"),
    }

    def word(s):
        return h(t(*labels[s]) if s in labels else s)

    s = result["summary"]
    title = t("Wii U compatibility", "Compatibilidad de Wii U")
    a = [
        f'<!doctype html><html lang="{lang}"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><meta http-equiv="Content-Security-Policy" content="default-src &#39;none&#39;; style-src &#39;unsafe-inline&#39;"><title>CoffeePort · {title}</title><style>{_STYLE}</style><main>',
        f'<header><b class="brand">CoffeePort {h(result["coffeeport"])}</b><span><a href="Compatibility-en.html">English</a>　<a href="Compatibility-es.html">Español</a>　<a href="Compatibility.json" download>JSON ↓</a></span></header>',
        f"<h1>{title}</h1>",
        f"<p>{t('Automatic engine', 'Motor automático')} {h(result['engine'])} · wut {h(result['wut'])} · "
        + t(
            "Local analysis of RPX, RPL and saved logs.",
            "Análisis local de RPX, RPL y registros guardados.",
        )
        + "</p>",
        '<div class="tiles">',
    ]
    for number, caption in [
        (s["titles"], t("Titles", "Títulos")),
        (s["functions"], t("Distinct functions", "Funciones distintas")),
        (s["data"], t("Data symbols", "Símbolos de datos")),
        (len(s["blockers"]), t("Confirmed blockers", "Bloqueos confirmados")),
    ]:
        a.append(f"<div><b>{number}</b>{caption}</div>")
    a.append(
        "</div><p>"
        + t(
            "Counts use distinct titles with evidence of a reference. A declaration alone does not block a port. A lookup does not prove a call. No blockers does not guarantee playability.",
            "Se cuentan títulos distintos con referencias comprobables. Una declaración por sí sola no bloquea un port. Una petición no demuestra una llamada. La ausencia de bloqueos no garantiza que el juego funcione.",
        )
        + "</p>"
    )
    if result["warnings"]:
        a.append(
            '<section class="alert"><h2>'
            + t("Partial scan", "Análisis parcial")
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
            + t("Confirmed blockers", "Bloqueos confirmados")
            + "</h2>"
            + table(
                [
                    "ID",
                    t("Requester", "Solicitante"),
                    t("Provider or stage", "Proveedor o etapa"),
                    t("Symbol", "Símbolo"),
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
    a.append("<section><h2>" + t("System modules", "Módulos del sistema") + "</h2>")
    a.append(
        table(
            [
                t("Module", "Módulo"),
                t("Symbols", "Símbolos"),
                t("Titles", "Títulos"),
                t(
                    "Pending or provisional · titles",
                    "Pendiente o provisional · títulos",
                ),
                t("Blocked titles", "Títulos bloqueados"),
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
                t("Shared symbols", "Símbolos compartidos") + f" · {len(grouped)}",
                table(
                    [
                        t("Module", "Módulo"),
                        t("Name", "Nombre"),
                        t("Type", "Tipo"),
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
    a.append("</section><h2>" + t("By executable", "Por ejecutable") + "</h2>")
    a.append(
        "<p>"
        + t(
            "Implemented means registered by this engine. Only tests linked to the symbol earn a tested label. Signatures from wut still need ABI verification. Device and network features may be limited.",
            "Implementado indica que el motor registra el símbolo. Solo se indica probado cuando hay una prueba específica. Las firmas de wut quedan pendientes de verificar frente al código. Los dispositivos y la red pueden tener limitaciones.",
        )
        + "</p>"
    )

    def cells(r):
        ref = r["reference"]
        test = r.get("test") or r.get("policy_test", "")
        sig = ref.get("signature") or t("Signature pending", "Firma pendiente")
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
            + t("Earlier missing symbols", "Símbolos ausentes anteriormente")
            + f" · {item['previous_missing']}　"
            + t("Saved sessions", "Sesiones guardadas")
            + f" · {item['sessions']}</p>"
        )
        for issue in item["issues"]:
            a.append("<p>" + word(issue["stage"]) + " · " + h(issue["name"]) + "</p>")
        categories = [
            (
                "Attention",
                "Revisar",
                lambda r: (
                    r["blocking"]
                    or "observed_failure" in r["notes"]
                    or (r["active"] and r["support"] in ("pending", "provisional"))
                ),
            ),
            (
                "Dynamic lookups and calls",
                "Peticiones dinámicas y llamadas",
                lambda r: r.get("sessions"),
            ),
            (
                "Prior missing imports",
                "Importaciones que faltaban",
                lambda r: "prior_missing" in r["evidence"],
            ),
            ("Active references", "Referencias activas", lambda r: r["active"]),
            (
                "Declarations and indirect evidence",
                "Declaraciones e indicios indirectos",
                lambda r: not r["active"] and not r["substituted"],
            ),
            (
                "Replaced libraries",
                "Bibliotecas sustituidas",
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
                                    t("Symbol", "Símbolo"),
                                    t("Provider", "Proveedor"),
                                    t("Evidence", "Evidencia"),
                                    t("Support", "Soporte"),
                                    t("Reference", "Referencia"),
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
