"""Exercise the live draw formats with the owner's five startup screens and generated YUV data."""
import argparse
from pathlib import Path
import os
import re
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import xenos_build

root=Path(__file__).resolve().parents[1]
os.chdir(root)
sys.path.insert(0,str(root/"tools/shader"))
import game_shaders
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument("game",type=Path)
parser.add_argument("--effects",type=Path)
parser.add_argument("--trace",type=Path,help="Replay camera vertex declarations from the Switch stderr log")
parser.add_argument("--terrain-gpu",action="store_true",help="Exercise dependent vertex fetches on desktop OpenGL")
args=parser.parse_args()
if args.terrain_gpu and not args.effects:
    parser.error("--terrain-gpu requires --effects")
traces={}
combat={
    "43ef70e8fe9bd60a":"particle", "91ccce29de8c7086":"particle", "8e772f7fc93b15b6":"distort",
    "d414a046258a1347":"trail", "d452ccd1d2a91999":"trail", "7d73f19d30d3aadd":"trail",
    "9fdf1ae15a14eda0":"flash", "1e377f6a4e930920":"sprite",
    **dict.fromkeys(("d38a4d72b8d19aeb","ebeafbbd97e2fba3","93caf38dcdcb737a",
                     "2eac0212a52fbf1a","098930d4adb214e2","f0726921b600a976"),"shadow_solid"),
    "6fbc5e77fc385756":"shadow","64aefabeaaf90bfa":"infantry",
    "82e78fd6d37e0c68":"team","ce8c47baa254daa1":"team",
    "c84ee9b5651ed8c3":"surface","febf3a9b4291d94f":"surface"
}
live_pairs=set()
if args.trace:
    if not args.effects:
        parser.error("--trace requires --effects")
    for chunk in re.split(r"\[RA3 draw\] (?=(?:dma|auto) \d+ vs=)",args.trace.read_text(errors="replace"))[1:]:
        draw=re.match(r"(?:dma|auto) \d+ vs=(\w+) key=(\w+) ps=(\w+) result=(\w+)",chunk)
        if not draw or draw[4]=="offscreen":
            continue
        if draw[2]=="8b85c82194e92cdf" and draw[3] in ("5782b410d6bc7335","1e377f6a4e930920"):
            live_pairs.add((draw[2].upper(),"tracks"))
        elif draw[3] in combat:
            live_pairs.add((draw[2].upper(),combat[draw[3]]))
        elif draw[3]!="2a319919875061ed" and draw[4] not in ("mesh","terrain","model","layout"):
            continue
        fetches=[]
        sizes=[0,0]
        for slot,length,x,y,z in re.findall(r"\[RA3 input\] r\d+ mask=\w+ slot=(\d+) type=3 words=(\d+) fetch=(\w+) (\w+) (\w+)",chunk):
            sizes[int(slot)-94]=int(length)
            fetches.append((int(slot),int(x,16),int(y,16),int(z,16)))
        if not fetches:
            continue
        # Logs are sorted by destination. Put each full fetch before its
        # dependent minis, then let the real shader map reorder attributes.
        fetches.sort(key=lambda f:(f[0],(f[2]>>30)&1))
        payload=struct.pack("<QIII",int(draw[3],16),*sizes,len(fetches))
        traces.setdefault(draw[2].upper(),[]).append(payload+b"".join(struct.pack("<III",*f[1:]) for f in fetches))
    if not traces:
        raise ValueError("No camera inputs in log")
if os.name=="nt":
    os.environ["PATH"]=str(Path(os.getenv("UCRT64","C:/msys64/ucrt64"))/"bin")+os.pathsep+os.environ["PATH"]
screens=[]
for name in ("English.big","Spanish.big"):
    archive=(args.game/"Data"/name).read_bytes()
    for path,start,size in game_shaders.big_entries(archive):
        if path not in ("bootupscreen.tga","postbootupscreen.tga","postbootupscreen_esrb.tga"):
            continue
        image=game_shaders.unpack(archive[start:start+size])
        if image[:3]!=b"\0\0\2" or struct.unpack_from("<HHB",image,12)!=(1280,720,24):
            raise ValueError("Unexpected title texture")
        screens.append(image[18:18+1280*720*3])
if len(screens)!=5:
    raise ValueError("Expected five EN/ES startup screens")
with TemporaryDirectory(dir="out") as temp:
    binary=Path(temp).resolve()/("screen.exe" if os.name=="nt" else "screen")
    subprocess.run([os.getenv("CXX","g++"),"-std=c++23","-O2","-Wall","-Wextra","-Werror",
                    "-Ira3_nvk/src/gpu",*xenos_build.options(),"tests/screen_draw_test.cpp",
                    "-ffunction-sections","-fdata-sections","-Wl,--gc-sections","-o",binary],check=True)
    command=[binary]
    if args.effects:
        archive=Path(temp)/"world.bin"
        effects=args.effects
        with archive.open("wb") as dst:
            for shader in sorted((effects/"runtime-depth/host").glob("*.gvert.glsl")):
                name=re.search(r"shader_([A-F0-9]+)\.vert",shader.read_text().splitlines()[1])[1]
                code=(effects/"programs/vs_g"/f"shader_{name}.ucode.bin.vert").read_bytes()
                key=shader.name[7:23]
                mapping=(effects/"runtime-depth/romfs/shaders"/f"shader_{key}.gmap").read_bytes()
                dst.write(struct.pack("<QII",int(key,16),len(code)//4,len(mapping)))
                dst.write(code+mapping)
                records=traces.pop(key.upper(),[])
                dst.write(struct.pack("<I",len(records))+b"".join(records))
        if traces:
            raise ValueError(f"Unmatched cameras {list(traces)}")
        command.append(archive)
    subprocess.run(command,input=b"".join(screens),check=True,timeout=30)
    if args.terrain_gpu:
        import terrain_grid as grid
        gpu=Path(temp).resolve()/("grid.exe" if os.name=="nt" else "grid")
        subprocess.run([os.getenv("CXX","g++"),"-std=c++23","-O2","-Wall","-Wextra","-Werror",
                        "-DRA3_GRID_TEST","-Ira3_nvk/src/gpu","tests/texture_host.cpp","-lSDL2","-o",gpu],check=True)
        vertex=Path(temp)/"grid.vert"
        import world_effects
        fragments=world_effects.generate(Path(temp))
        shaders=Path("ra3_nvk/src/gpu/shaders")
        subprocess.run([gpu,shaders/"present.vert",shaders/"outline.frag","--outline"],check=True,timeout=20)
        host=args.effects/"runtime-depth/host"
        for vs,ps,mode in (("BEECAB170DC8D7A4","0562B42EC70DC083","--inset"),
                           ("A09D15C344237F6B","A485E7DB21092E79","--tint")):
            subprocess.run([gpu,host/f"shader_{vs}.gvert.glsl",host/f"shader_{ps}.frag.glsl",mode],
                           check=True,timeout=20)
        for ocean in world_effects.ocean_vertices(Path(temp),args.effects/"runtime-depth/romfs/shaders"):
            mode="--ocean124" if "949B771EE8BB41AF" in ocean.name else "--ocean33"
            for name in ("water","water_detail","water_coast","water_sky"):
                subprocess.run([gpu,ocean,fragments[name],mode],check=True,timeout=20)
        tracks=host/"shader_8B85C82194E92CDF.gvert.glsl"
        subprocess.run([gpu,tracks,fragments["tracks"],"--tracks"],check=True,timeout=20)
        for key,kind in sorted(live_pairs):
            live=host/f"shader_{key}.gvert.glsl"
            subprocess.run([gpu,live,fragments[kind],"--link"],check=True,timeout=20,stdout=subprocess.DEVNULL)
        print(f"PASS: {len(live_pairs)} captured vertex and fragment program pairs linked.",flush=True)
        fragment=fragments["terrain"]
        subprocess.run([gpu,world_effects.SOURCE/"terrain_grid.vert",fragment,"--native"],check=True,timeout=20)
        source=grid.specialize((host/(grid.STEM+".gvert.glsl")).read_text(),
                              (args.effects/"runtime-depth/romfs/shaders"/(grid.STEM+".gmap")).read_bytes())
        vertex.write_text(source)
        subprocess.run([gpu,vertex,fragment,"--link"],check=True,timeout=20)
        source=source.replace("void main() {","layout(std430,binding=0) buffer Check {vec4 values[];};\nvoid main() {")
        vertex.write_text(source[:source.rindex("}")]+"values[gl_VertexID]=vec4(in_0.xy,in_5.x,in_6.z);\n}\n")
        subprocess.run([gpu,vertex,fragment],check=True,timeout=20)
        detail=fragment.with_name("terrain_overlay.frag")
        live=host/"shader_43ADBB74D4A416B1.gvert.glsl"
        subprocess.run([gpu,live,detail,"--link"],check=True,timeout=20)
        vertex.write_text("""#version 460
layout(location=0) out vec4 uv;
layout(location=1) out vec4 lighting;
layout(location=6) out vec4 light;
layout(location=7) out vec4 tint;
void main() {
    light=vec4(0.0);
    int col=(gl_VertexID/3)%3, v=gl_VertexID%3;
    lighting=vec4(gl_VertexID<9 ? 1.0 : float(col)*0.25);
    vec2 p=vec2((v<<1)&2,v&2);
    uv=vec4((float(col)+0.5)/3.0,0.5,0,0);
    tint=vec4(col==2 ? 0.0 : 0.5);
    gl_Position=vec4((float(col)+0.75*p.x)*2.0/3.0-1.0,p.y*2.0-1.0,0,1);
}
""")
        subprocess.run([gpu,vertex,detail,"--detail"],check=True,timeout=20)
        for name in ("infantry","team"):
            subprocess.run([gpu,vertex,fragments[name],"--"+name],check=True,timeout=20)
        for kind,location in (("shadow",1),("sprite",1),("flash",3),("trail",2),("particle",6),("distort",7)):
            extra="layout(location=1) out vec4 maskUV;" if kind=="flash" else ""
            assign="maskUV=vec4(5.0/6.0,0.5,0,0);" if kind=="flash" else ""
            if kind in ("particle","distort"):
                extra="layout(location=3) out vec4 nextFrame;"
                assign="nextFrame=uv;"
            vertex.write_text(f"""#version 460
layout(location=0) out vec4 uv;
layout(location={location}) out vec4 value;
{extra}
void main() {{
    int col=gl_VertexID/3, v=gl_VertexID%3;
    vec2 p=vec2((v<<1)&2,v&2);
    uv=vec4((float(col)+0.5)/3.0,0.5,0,0);
    value=vec4({0.25 if kind=="shadow" else 0.5},1,1,1);
    {assign}
    gl_Position=vec4((float(col)+0.75*p.x)*2.0/3.0-1.0,p.y*2.0-1.0,0,1);
}}
""")
            mode="--caster" if kind=="shadow" else "--effect"
            subprocess.run([gpu,vertex,fragments[kind],mode],check=True,timeout=20)
            if kind=="shadow":
                subprocess.run([gpu,vertex,fragments["shadow_solid"],"--solid"],check=True,timeout=20)
