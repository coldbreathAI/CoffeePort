# CoffeePort offline installer

CoffeePort installs for the current user on Windows x64 with .NET Framework 4.8.
Setup runs offline without administrator privileges.

## Build the installer

Use Windows x64, Python 3.13 and the .NET Framework compiler. Prepare both
verified engines, the portable toolchain and the Python dependencies as described
in the [build guide](../../docs/BUILD.md). Run this command from the project root.

~~~powershell
.\.venv\Scripts\python.exe -B tools\pack.py --installer
~~~

The command stages `CoffeePort.exe` and its complete `_internal` folder in
`local\candidateCoffee\dist\CoffeePort`. It writes one installer to
`local\candidateCoffee\CoffeePort-Setup-0.4.35.exe` and refuses to overwrite an existing installer.

The [icon source](../../coffee_assets/brand/CoffeePort.svg) embeds the original banner textures. See the [artwork notice](../../resources/artwork/NOTICE.txt). The app, installer and uninstaller share
the 16–256 px variants. Run `tools/pack.py --icon-only` to refresh the ICO
and `tools/brand.py --header` to refresh the launcher header after a change.
The brand files include SVG wordmarks, Lucide icons, Nunito fonts, the UI palette and both
license files. Artwork samples and design references stay out of the build.

## Check the package

The [installer builder](build.py) lists the optional guides, notices and source archive
allowed at the distribution root. It rejects unexpected root files, known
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

## Install or repair

The installer opens in English. Select **ES** for Spanish. Under **Application folder**,
use **Browse…** or enter the full path of a new or empty local folder. **Default**
restores `%LOCALAPPDATA%\Programs\CoffeePort\0.4.35`. Windows resolves that path for the
current account. Selecting a drive root in the picker adds `CoffeePort\0.4.35`.

Setup needs write access to the folder and its parent. It rejects network paths, links,
paths too long for the bundled tools and folders containing unrelated files.
Each installation has its own entry in Windows **Installed apps** and can have its own
desktop shortcut. Custom copies include the drive letter in the display name.

To repair a copy, select its installation folder again. Missing files are restored.
If application files have changed, setup stops before replacing them. The original
0.4.24 uninstaller remains valid when repairing that release in its default folder.
Choosing another folder creates a separate copy. Existing projects and settings stay in place.

### Unattended installation

Use `--install` for the default location or `--install "D:\Apps\CoffeePort"`
for a custom folder. Both perform the same checks and registration, create a desktop shortcut and leave
the app closed. Use `--verify` to validate the payload in a temporary directory
without installing. Both commands return 0 on success and 1 on failure. An
unsupported argument combination returns 2.

~~~powershell
$setup = (Resolve-Path -LiteralPath '.\local\candidateCoffee\CoffeePort-Setup-0.4.35.exe').Path
$process = Start-Process -FilePath $setup -ArgumentList '--install' -WindowStyle Hidden -Wait -PassThru
if ($process.ExitCode -ne 0) { throw "Setup failed ($($process.ExitCode))" }
~~~

## Uninstall

To remove one copy, use its entry in Windows **Installed apps** or run `Uninstall.exe` in that folder.
The uninstaller checks the compiled inventory and keeps changed or additional files.
It runs a disposable copy from the Windows temporary folder so the installed executable
can be removed. The installer and uninstaller are unsigned. The checksums verify
file integrity. They cannot establish who published the package.
