"""Exercise the actual startup hooks with a temporary SD tree, for both runtimes."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from tests.test_community_services import ROOT, WW

SRC = ROOT / "native/src"
TITLE = "A Story + A Sequel"
DEDICATED = "New Super Mario Bros. U + New Super Luigi U"
ROOT_SD = "sdmc:/switch/CoffeePort/games"

PRELUDE = r"""
#include "coffee_game_dir.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <sys/stat.h>
#include <dirent.h>
#include <cstring>
#include <vector>
#include <algorithm>
namespace fs = std::filesystem;
namespace main_switch { void start(); }
namespace render { void register_deko3d() {} }
namespace host { void place_thread(int) {} }
static const char* nexo_base_path;
static void log_flush() {}
static constexpr const char* nexo_edition="A Story + A Sequel";
#define NEXO_PORT_VERSION "dedicated"
#define NEXO_AUTOMATIC_RELEASE "automatic"
namespace host { static void* executable_base(){return nullptr;} }
static int sd_chdir(std::string_view path) {
    if(!path.starts_with("sdmc:/"))return -1;
    std::error_code ec;
    fs::current_path(fs::path("card")/path.substr(6),ec);
    return ec ? -1 : 0;
}
static int sd_mkdir(const char* path) {
    std::error_code ec;
    return fs::create_directory(path,ec)?0:-1;
}
#define mkdir(name,mode) sd_mkdir(name)
#define chdir(name) sd_chdir(name)
#define LOG(...) (std::fprintf(stderr,__VA_ARGS__),std::fputc('\n',stderr))
#define fatal(...) std::exit(11)
#define localtime_r(src,dst) (*(dst)=*std::localtime(src))
#define __SWITCH__ 1
"""

MAIN = r"""
int main(int argc, char** argv) {
    assert(argc>=2);
    nexo_base_path=argv[1];
    static_assert(coffee_game_dir::valid_folder("Episode Ω II + III"));
    static_assert(!coffee_game_dir::valid_folder("a\\b"));
    static_assert(!coffee_game_dir::valid_folder(" "));
    static_assert(!coffee_game_dir::valid_folder("foo/../bar"));
    static_assert(!coffee_game_dir::valid_folder("abc..."));
    static_assert(!coffee_game_dir::valid_folder("a:bad"));
    static_assert(!coffee_game_dir::valid_folder(std::string_view("a\0b",3)));
    main_switch::start();
    assert(config_dir()==".");
    assert(fs::is_regular_file("game/code/test.rpx"));
    assert(fs::is_directory("game/content"));
    assert(fs::is_directory("save"));
    return 0;
}
"""


class CoffeeGameDir(unittest.TestCase):
    def test_isolation(self):
        source = (SRC / "platform/main_switch.cpp").read_text(encoding="utf-8")
        host = (SRC / "platform/host.h").read_text(encoding="utf-8")
        first = source.index("static void start_session_logs(")
        logs = source[first : source.index("\n#ifdef NEXO_GENERIC", first)]
        entry = source[source.index("void main_switch::start(){") :]
        config = host[host.index("inline std::string config_dir()") : host.index('\n}\n#include "host_switch.h"')]
        driver = PRELUDE + config + "\n" + logs + entry + MAIN
        tool = next((WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None)
        compiler = tool or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler)
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "startup.cpp"
            path.write_text(driver, encoding="utf-8")
            for name in (TITLE, DEDICATED):
                with self.subTest(name=name):
                    exe = path.with_suffix(".exe")
                    generic = name != DEDICATED
                    flags = ["-DNEXO_GENERIC=1"] if generic else []
                    subprocess.run(
                        [compiler, "-std=c++20", "-static", "-I", SRC, *flags, path, "-o", exe],
                        check=True, timeout=60, cwd=work,
                    )
                    base = Path(work) / "card/switch"
                    old = base / name
                    (old / "save").mkdir(parents=True)
                    (old / "save/slot").write_bytes(b"old")
                    dest = base / "CoffeePort/games" / name
                    target = f"{ROOT_SD}/{name}"

                    def launch(folder, status=0, command=exe):
                        result = subprocess.run([command, folder], check=False, cwd=work, timeout=10)
                        self.assertEqual(result.returncode, status)

                    launch(target, 11)
                    self.assertFalse(dest.exists())
                    (dest / "game/code").mkdir(parents=True)
                    (dest / "game/code/test.rpx").touch()
                    (dest / "game/content").mkdir()
                    if generic:
                        for rejected in (
                            "sdmc:/switch/" + name,
                            ROOT_SD + "/",
                            ROOT_SD + "/..",
                            ROOT_SD + "Ext/" + name,
                            ROOT_SD + "//" + name,
                            target + "/../" + name,
                            target + "/save",
                            target + "//",
                        ):
                            launch(rejected, 11)
                        self.assertFalse((dest / "logs").exists())
                    launch(target)
                    report = next((dest / "logs").glob("coffeeport_*.log"))
                    self.assertIn(f"[coffeeport] {name}", report.read_text())
                    self.assertNotIn("nexo", report.read_text().lower())
                    self.assertFalse((dest / "save/slot").exists())
                    (dest / "save/slot").write_bytes(b"current")
                    launch(target + "/")
                    self.assertEqual((dest / "save/slot").read_bytes(), b"current")
                    self.assertEqual((old / "save/slot").read_bytes(), b"old")
                    self.assertFalse((old / "logs").exists())
