# RA3 - direct calls to game functions that have no hook.
#
# With GCC every recompiled function sub_X is a weak alias of __imp__sub_X (DEFINE_REX_FUNC, ra3_pch.h),
# so that one of our REX_HOOK_RAW(sub_X) replaces it at link time. The codegen always calls sub_X, and the
# compiler cannot inline a weak function into another (a hook could replace it): not within the same file
# and not with LTO. This step changes `sub_X(ctx, base);` into `__imp__sub_X(ctx, base);` when sub_X has no
# hook, which is exactly the same function, but can now be inlined.
#
# Any 82xxxxxx address that appears in the app or SDK sources or in the toml files counts as hooked (the
# D3D trace builds its hooks with sub_##addr). That is slightly more than needed and safe; it is also
# checked against the sub_ symbols the compiled objects really define by tests/check_runtime.py.
#
# It does not touch ra3_init.cpp or ra3_register.cpp: the dispatch table for indirect calls still
# points to sub_X and sees the hooks. It has to be run again after every codegen.
#
# Usage: py tools/llamadas_directas.py [--deshacer] [--gen <generated folder>] [--enganchadas <list>]
#   --gen and --enganchadas: for the tree of another edition (tools/editions/crear_arbol.py), with the
#   list of hooked addresses of the Spanish edition already translated.
import os
import re
import sys

RAIZ = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GEN = os.path.join(RAIZ, 'ra3', 'generated', 'default')


def fuentes(juego):
    # The manifest lives under ra3/, but the Switch and desktop targets share the hooks in ra3_nvk/.
    manifiestos = [os.path.join(juego, f) for f in sorted(os.listdir(juego)) if f.endswith('_manifest.toml')]
    return [os.path.join(juego, 'src'), os.path.join(RAIZ, 'ra3_nvk', 'src'),
            os.path.join(RAIZ, 'ra3', 'overrides.toml'), os.path.join(RAIZ, 'sdk', 'src'), os.path.join(RAIZ, 'sdk', 'include'),
            os.path.join(juego, 'overrides.toml'), os.path.join(juego, 'huecos.toml'), *manifiestos,
            os.path.join(juego, 'CMakeLists.txt')]


def enganchadas(juego):
    nombres = set()
    for raiz in fuentes(juego):
        if os.path.isfile(raiz):
            rutas = [raiz]
        else:
            rutas = [os.path.join(d, f) for d, _, fs in os.walk(raiz) for f in fs
                     if not f.endswith(('.a', '.obj', '.o', '.png', '.jpg', '.bin'))]
        for ruta in rutas:
            try:
                with open(ruta, encoding='utf-8', errors='ignore') as archivo:
                    texto = archivo.read()
            except OSError:
                continue
            for m in re.findall(r'(?<![0-9A-Fa-f])(82[0-9A-Fa-f]{6})(?![0-9A-Fa-f])', texto):
                nombres.add('sub_' + m.upper())
    return nombres


def main():
    deshacer = '--deshacer' in sys.argv
    gen = sys.argv[sys.argv.index('--gen') + 1] if '--gen' in sys.argv else GEN
    if '--enganchadas' in sys.argv:
        with open(sys.argv[sys.argv.index('--enganchadas') + 1], encoding='utf-8') as archivo:
            con_gancho = set(archivo.read().split())
    else:
        con_gancho = enganchadas(os.path.dirname(os.path.dirname(os.path.abspath(gen))))
    # A second run must repair calls optimized before a hook was added.
    llamada = re.compile(r'(?<!\w)(?:__imp__)?(sub_[0-9A-F]{8})(\(ctx, base\);)')

    def cambiar(m):
        nonlocal cambiadas
        indirecta = deshacer or m[1] in con_gancho
        nueva = ('' if indirecta else '__imp__') + m[1] + m[2]
        cambiadas += nueva != m[0]
        return nueva

    cambiadas = 0
    ficheros = 0
    for f in sorted(os.listdir(gen)):
        if not (re.match(r'\w+_recomp\.\d+\.cpp$', f)):
            continue
        ruta = os.path.join(gen, f)
        with open(ruta, encoding='utf-8') as archivo:
            texto = archivo.read()
        nuevo = llamada.sub(cambiar, texto)
        if nuevo != texto:
            with open(ruta, 'w', encoding='utf-8', newline='\n') as archivo:
                archivo.write(nuevo)
            ficheros += 1
    print('%s: %d llamadas en %d ficheros; %d direcciones con gancho respetadas' %
          ('deshecho' if deshacer else 'directas', cambiadas, ficheros, len(con_gancho)))


if __name__ == '__main__':
    main()
