"""Build the host library, single-file lab, and AlphaPrism test module."""
import argparse, json, os, pathlib, subprocess, sys, importlib.util
P=pathlib.Path
ROOT=P(__file__).resolve().parents[1]
os.chdir(ROOT)
B=P("build")
B.mkdir(exist_ok=True)
MENU=json.loads(P("menu.json").read_text())
SMOD_MENU=MENU[:7]+MENU[8:]
COMMON=["-std=c11","-Wall","-Wextra","-Werror","-O2","-ffp-contract=off","-fno-fast-math","-Isrc"]
SOURCE="src/grail.c"

def run(*args,**kwargs):
    if args[0]=='zig' and importlib.util.find_spec('ziglang'):
        args=(sys.executable,'-m','ziglang',*args[1:])
    subprocess.run([str(x) for x in args],check=True,**kwargs)

def host():
    run(os.environ.get("CC","cc"), *COMMON, "-fPIC","-shared",SOURCE,"-o",B/"libgrail.so")

def wasm():
    run("zig","cc","-target","wasm32-freestanding","-nostdlib","-ffreestanding","-fno-builtin",
        *COMMON,"-c",SOURCE,"-o",B/"web.o")
    run("zig","wasm-ld","--no-entry","--export-all","--strip-all",B/"web.o","-o",B/"grail.wasm")

def arm():
    loader=P(os.environ.get("PRISM_LOADER",ROOT.parents[2]/"prism-loader")).resolve()
    sdk=loader/"tools/native_camera/mlv2/mod_v2.ld"
    if not sdk.is_file():
        raise SystemExit("Set PRISM_LOADER to an AlphaPrism prism-loader source checkout.")
    obj=B/"grail.o"
    elf=B/"grail.elf"
    run("zig","cc","-target","thumb-linux-gnueabi","-mcpu=cortex_a5","-mfloat-abi=softfp",
        *COMMON, "-Oz","-mthumb","-ffreestanding","-fno-stack-protector","-fno-builtin",
        "-fpie","-fvisibility=hidden","-fno-unwind-tables","-fno-asynchronous-unwind-tables",
        "-nostdlib","-DPRISM","-c",SOURCE,"-o",obj)
    run("zig","ld.lld","--build-id=none","--no-undefined","-T",sdk,"-e","hg_on",obj,"-o",elf)
    options=[]
    for name,dflt,values in SMOD_MENU:
        options+=["--submenu-item",f'{name}:{dflt}:{"|".join(values)}']
    run(sys.executable,"-m","tools.research.pack_mod_v2",
        "--elf",elf.resolve(),"--out",(B/"GRAIL.mod").resolve(),
        "--name","Time Lapse Overdrive","--on","hg_on","--off","hg_off","--bss","12288",
        "--submenu-bss-off","0","--submenu-cfg","hg_cfg_changed",*options,cwd=loader)
def web():
    import base64, io, zipfile
    wasm()
    html=P("web/index.html").read_text().replace("@@MENU@@",json.dumps(MENU)).replace("@@APP@@",P("web/app.js").read_text())
    stream=io.BytesIO()
    sources=[P(name) for name in ("menu.json","Makefile","LICENSE","NOTICE.md","README.md",
             "requirements.txt","requirements-ui.txt","requirements-camera.txt",".gitignore",".gitattributes")]
    patterns=("src/*.c","src/*.h","tests/*.py","tests/*.js","tools/*.py","docs/*.md",
              "docs/simulator-*.webp","web/*.html","web/*.js","reference/intervalometer/*.js")
    for pattern in patterns:
        sources.extend(P(".").glob(pattern))
    with zipfile.ZipFile(stream,"w") as z:
        for f in sorted(sources):
            entry=zipfile.ZipInfo((P("holy_grail")/f).as_posix())
            entry.external_attr=0o100644<<16
            z.writestr(entry,f.read_bytes(),compress_type=zipfile.ZIP_DEFLATED)
    html=html.replace("@@SOURCE@@",base64.b64encode(stream.getvalue()).decode())
    html=html.replace("@@WASM@@",base64.b64encode((B/"grail.wasm").read_bytes()).decode())
    (B/"Time-Lapse-Overdrive.html").write_text(html)

if __name__=='__main__':
    p=argparse.ArgumentParser()
    p.add_argument('tasks',nargs='+',choices=['host','arm','wasm','web'])
    for task in p.parse_args().tasks: globals()[task]()
