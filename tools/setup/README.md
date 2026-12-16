# CoffeePort offline setup

Use Windows x64, Python 3.13 and the local .NET Framework compiler to build the installer.
The person installing CoffeePort needs Windows x64 with .NET Framework 4.8 available.
No elevated privileges or network requests are needed by setup.

From the project directory, with the two verified engines, portable toolchain and
Python dependencies available locally, build the full application and installer.

~~~powershell
.\.venv\Scripts\python.exe -B tools\pack.py --installer
~~~

The single installer is `local\candidateCoffee\CoffeePort-Setup-0.4.23.exe`.
The command refuses to overwrite an existing installer. It stages CoffeePort.exe
and its complete `_internal` folder in `local\candidateCoffee\dist\CoffeePort`.
Windows shows the CoffeePort name and symbol. The local vector source is
`coffee_assets/marca/CoffeePort.svg`. The app, installer and uninstaller share
the 16–256 px variants. Run `tools/pack.py --icon-only` to refresh the ICO
and `tools/brand.py --header` to refresh the launcher header after a change.
The brand files include
the supplied SVG wordmarks, Lucide icons, Nunito fonts, UI palette and both
license files. Artwork samples and design references stay out of the build.

The only optional files at the root are README.txt, LEEME.txt, TERCEROS.txt,
FORMATOS.txt and Fuentes.zip. The builder rejects unexpected root files, known
data formats, log files and session directories. For each bundled engine,
the builder checks that the directory under `_internal/engines` matches
the lowercase SHA-256 digest of `runtime.json`. The only other files in
that directory are flat `.a`, `.o`, `.h` and `.txt` files.
Check the contents of the distribution before packaging it.

Setup embeds a compressed payload and a manifest of SHA-256 digests.
The builder runs a hidden extraction and verification test in a temporary directory.
The separate smoke test checks the setup window in both languages, offline
assets, license files, multiple engines, version isolation, preservation of
additional files, repair, shortcut creation and rejection of a damaged package.
Neither test makes changes to the user's Installed apps or desktop.

~~~powershell
.\.venv\Scripts\python.exe -B tools\setup\smoke.py
~~~

The installer opens in English. Use ES for Spanish. It installs version 0.4.23 in
`%LOCALAPPDATA%\Programs\CoffeePort\0.4.23`, registers it in the current user's Installed apps,
and offers a CoffeePort 0.4.23 desktop shortcut. Other versions and projects stay in place.
Running the same installer again restores missing files. If application files have changed,
setup stops before replacing them. Move changed files somewhere safe before retrying.

For an unattended install, run the installer with `--install`. It performs
the same file checks and registration, creates a desktop shortcut, and leaves
the app closed. Use `--verify` to validate the payload in a temporary directory
without installing. Both commands return 0 on success and 1 on failure. An
unsupported argument combination returns 2.

~~~powershell
$setup = (Resolve-Path -LiteralPath '.\local\candidateCoffee\CoffeePort-Setup-0.4.23.exe').Path
$process = Start-Process -FilePath $setup -ArgumentList '--install' -WindowStyle Hidden -Wait -PassThru
if ($process.ExitCode -ne 0) { throw "Setup failed ($($process.ExitCode))" }
~~~

To remove this version, use Windows Installed apps or the installed Uninstall.exe.
The uninstaller checks the compiled inventory and keeps changed or additional files.
It runs a disposable copy from the Windows temporary folder so the installed executable
can be removed. The installer and uninstaller are unsigned. The checksums verify
file integrity. They cannot establish who published the package.
