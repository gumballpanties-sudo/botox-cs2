"""Run from an x64 Visual Studio developer prompt. Uses D3D11 software rendering."""

import pathlib
import re
import subprocess
import tempfile


ROOT = pathlib.Path(__file__).resolve().parents[1]


def declaration(source, name):
    return re.search(rf"const char {name}\[\] =.*?;\n", source, re.S)[0]


def main():
    fx = (ROOT / "core/features/screen/fx.cpp").read_text(encoding="utf-8")
    glow = (ROOT / "core/features/esp/inner_glow.cpp").read_text(encoding="utf-8")
    shaders = glow[glow.index("#define IG_GAUSS_FN"):glow.index("/* bones mode 1/2")]
    with tempfile.TemporaryDirectory() as work:
        work = pathlib.Path(work)
        (work / "shaders.h").write_text(
            declaration(fx, "k_prelude") + declaration(fx, "k_vertex") + shaders,
            encoding="utf-8",
        )
        subprocess.run(["cl", "/nologo", "/EHsc", "/std:c++17", "/I" + str(work),
                        str(ROOT / "checks/inner_glow_test.cpp"), "d3d11.lib",
                        "d3dcompiler.lib"], cwd=work, check=True)
        subprocess.run([str(work / "inner_glow_test.exe")], cwd=work, check=True)


if __name__ == "__main__":
    main()
