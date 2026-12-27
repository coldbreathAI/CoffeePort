"""Verify isolated engine selection with synthetic NRO pairs and the host SHA-256 provider."""

import hashlib
import json
import os
import shutil
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

from native.launcher.approvals import generate
from tests.test_community_services import ROOT, WW

SDK_SIGNATURES = r"""
#pragma once
#include <cassert>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#else
#include <openssl/sha.h>
#endif
struct Sha256Context { std::vector<unsigned char> data; };
inline void sha256ContextCreate(Sha256Context*) {}
inline void sha256ContextUpdate(Sha256Context* ctx, const unsigned char* p, size_t count) {
    ctx->data.insert(ctx->data.end(), p, p+count);
}
inline void sha256ContextGetHash(Sha256Context* ctx, unsigned char* out) {
#ifdef _WIN32
    assert(!BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, ctx->data.data(),
                       ULONG(ctx->data.size()), out, 32));
#else
    assert(SHA256(ctx->data.data(), ctx->data.size(), out));
#endif
}
"""

PROBE = r"""
#include "updates.h"
#include <cassert>
#include <fstream>
using namespace local_updates;
int main() {
    coffee_library::Status s;
    auto games=coffee_library::library(s,"./games");
    assert(games.size()==1 && games[0].ready() && !games[0].supportsReturn);
    auto installed=games[0];
    const auto& pair=approved[0];
    const auto path=executable(pair);
    assert(path=="updates/00050000DEADBEEF/CoffeePort.nro");
    auto& g=games[0];
    std::vector<unsigned> seen;
    Progress progress{[&](const string& name,unsigned pct){
        assert(name==g.title && pct<=100);
        seen.push_back(pct);
        return true;
    }};
    scan(games,&progress);
    assert(seen.front()==0 && seen.back()==100 && std::is_sorted(seen.begin(),seen.end()));
    assert(progress.done==progress.total && seen.size()>2 && !progress.stopped);
    assert(g.replacement==path && g.engine=="0.4.36" && g.supportsReturn && g.shortReturn && g.level==3);
    assert(g.folder==installed.folder && g.file==installed.file && g.executable()==path);
    seen.clear();
    assert(recheck(g,&progress));
    assert(seen.front()==0 && seen.back()==100 && std::is_sorted(seen.begin(),seen.end()));
    auto cancelled=g;
    Progress stop{[](const string&,unsigned pct){return pct<1;}};
    assert(!recheck(cancelled,&stop) && stop.stopped && cancelled.replacement.empty());
    auto bad=installed;
    bad.engine="0.4.36";
    assert(!use(bad,pair,path));
    bad.engine="0.4.37";
    assert(!use(bad,pair,path));
    bad=installed;
    bad.id=bad.expected="Another folder";
    assert(!use(bad,pair,path));
    for (int i=0;i<4;i++) {
        Pair rejected=pair;
        if(i==0)rejected.original=pair.update;
        if(i==1)rejected.update=pair.original;
        if(i==2)rejected.guest=pair.original;
        if(i==3)rejected.rpx="missing.rpx";
        bad=installed;
        assert(!use(bad,rejected,path) && bad.replacement.empty());
    }
    std::ofstream(path,std::ios::binary|std::ios::app).put('x');
    assert(!recheck(g) && g.replacement.empty() && g.engine==installed.engine);
    assert(g.executable()==installed.file && !g.supportsReturn && !g.shortReturn);
    assert(!std::remove(path.c_str()));
    scan(games);
    assert(recheck(g) && g.executable()==installed.file);
}
"""


def nro(version, guest=None):
    ro = f"sdmc:/switch/CoffeePort/games/Sample Title\0, CoffeePort {version}, build %s %s".encode()
    if guest:
        ro += b", CP_RETURN_V1, CP_SHORT_EXIT\0"
        ro = ro.ljust(128 * 1024 - 128 - 10, b"\0") + guest.encode()
    ro += b"\0"
    header = bytearray(128)
    header[16:20] = b"NRO0"
    struct.pack_into("<II", header, 40, 128, len(ro))
    struct.pack_into("<I", header, 24, 128 + len(ro))
    return header + ro


class LauncherUpdates(unittest.TestCase):
    def test_strict_pair_and_fallback(self):
        compiler = next((WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None)
        compiler = compiler or shutil.which("clang++") or shutil.which("g++")
        with tempfile.TemporaryDirectory() as work:
            folder = Path(work)
            game = folder / "games/Sample Title"
            (game / "game/code").mkdir(parents=True)
            (game / "game/content").mkdir()
            (game / "save").mkdir()
            (game / "save/item").write_bytes(b"untouched")
            guest = hashlib.sha256(b"fixture").hexdigest()
            (game / "game/code/test.rpx").write_bytes(b"fixture")
            original, update = nro("0.4.22"), nro("0.4.36", guest)
            (game / "game.nro").write_bytes(original)
            new = folder / "updates/00050000DEADBEEF"
            new.mkdir(parents=True)
            (new / "CoffeePort.nro").write_bytes(update)
            row = {"title_id": new.name, "original_sha256": hashlib.sha256(original).hexdigest(),
                       "update_sha256": hashlib.sha256(update).hexdigest(), "rpx_name": "test.rpx", "rpx_sha256": guest}
            manifest = folder / "updates.json"
            manifest.write_text(json.dumps([row]))
            (folder / "approved.inc").write_text(generate(manifest))
            for invalid in [[], [row, row], [dict(row, title_id="../invalid")],
                            [dict(row, rpx_name="../test.rpx")], [dict(row, original_sha256=guest[:63])]]:
                manifest.write_text(json.dumps(invalid))
                with self.assertRaises(ValueError):
                    generate(manifest)
            sdk = folder / "switch/crypto"
            sdk.mkdir(parents=True)
            (sdk / "sha256.h").write_text(SDK_SIGNATURES)
            launcher = ROOT / "native/launcher"
            # Map only the fixed SD prefix, retaining the actual launch checks.
            code = (launcher / "updates.h").read_text(encoding="utf-8")
            (folder / "updates.h").write_text(code.replace("sdmc:/switch/CoffeePort/updates/", "updates/"))
            (folder / "probe.cpp").write_text(PROBE)
            exe = folder / "probe.exe"
            link = ["-D_WIN32_WINNT=0x0A00", "-static", "-lbcrypt"] if os.name == "nt" else ["-lcrypto"]
            subprocess.run([compiler, "-std=c++20", "-DCOFFEE_LOCAL_UPDATES=1", "-I", folder,
                            "-I", launcher, "-I", WW / "runtime/third_party/stb", "probe.cpp", *link,
                            "-o", exe], cwd=work, check=True, timeout=90)
            subprocess.run([exe], cwd=work, check=True, timeout=15)
            self.assertEqual((game / "game.nro").read_bytes(), original)
            self.assertEqual((game / "save/item").read_bytes(), b"untouched")


if __name__ == "__main__":
    unittest.main()
