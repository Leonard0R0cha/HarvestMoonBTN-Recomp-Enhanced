#!/usr/bin/env python3
"""Build dist-template/HarvestMoonBTN-Launcher.exe (on Linux: HarvestMoonBTN-Launcher-Linux; on macOS:
build/launcher-app/HarvestMoonBTN-Launcher.app) from dist-template/launcher.pyw (PyInstaller; it builds
for the system it runs on).

The exe carries the build scripts and the runtime sources (nothing of the game), so its
"Build from my disc" page can make the game anywhere: give a friend the launcher alone and they
build from their own disc. Rebuild it after changing launcher.pyw, the runtime or the tools.

usage: python tools/build_launcher.py      (needs: pip install pyinstaller)
"""
import ast, glob, importlib.util, os, re, shutil, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TPL = os.path.join(ROOT, 'dist-template')
IS_MAC = sys.platform == 'darwin'
NAME = 'HarvestMoonBTN-Launcher' if os.name == 'nt' or IS_MAC else 'HarvestMoonBTN-Launcher-Linux'


def script_imports():
    """standard-library modules build.py and tools/*.py import: the exe runs those scripts with the
    Python it carries, and PyInstaller only packs what launcher.pyw itself imports, so a module only
    a script uses would be missing for whoever builds from the launcher alone"""
    mods = set()
    for path in [os.path.join(ROOT, 'build.py')] + glob.glob(os.path.join(ROOT, 'tools', '*.py')):
        with open(path, encoding='utf-8') as f:
            tree = ast.parse(f.read(), path)
        for node in ast.walk(tree):
            if isinstance(node, ast.Import):
                mods.update(a.name for a in node.names)
            elif isinstance(node, ast.ImportFrom) and node.module and not node.level:
                mods.add(node.module)
    return sorted(m for m in mods if m.split('.')[0] in sys.stdlib_module_names)


def version_file(work):
    """the exe's Windows version information (Properties > Details, Task Manager): product, description, the
    launcher's VERSION and the licence's copyright lines. An exe with none, around PyInstaller's bootloader,
    is what antivirus machine learning takes for malware"""
    with open(os.path.join(TPL, 'launcher.pyw'), encoding='utf-8') as f:
        version = re.search(r"^VERSION = '([0-9.]+)'", f.read(), re.M).group(1)
    with open(os.path.join(ROOT, 'LICENSE'), encoding='utf-8') as f:
        copyright = '; '.join(line.strip() for line in f if line.startswith('Copyright'))   # all of them
    nums = tuple((list(map(int, version.split('.'))) + [0, 0, 0])[:4])
    strings = [('CompanyName', 'HMBTN ReFarmed'),
               ('FileDescription', 'Harvest Moon: Back to Nature launcher (HMBTN ReFarmed)'),
               ('FileVersion', version), ('InternalName', NAME), ('LegalCopyright', copyright + ', MIT License'),
               ('OriginalFilename', NAME + '.exe'), ('ProductName', 'HMBTN ReFarmed'), ('ProductVersion', version)]
    path = os.path.join(work, 'version.txt')
    with open(path, 'w', encoding='utf-8') as f:
        f.write('VSVersionInfo(\n'
                '  ffi=FixedFileInfo(filevers=%r, prodvers=%r, mask=0x3f, flags=0x0, OS=0x40004, fileType=0x1,\n'
                '                    subtype=0x0, date=(0, 0)),\n'
                '  kids=[StringFileInfo([StringTable(%r, [%s])]),\n'
                '        VarFileInfo([VarStruct(%r, [1033, 1200])])])\n'
                % (nums, nums, '040904B0', ', '.join('StringStruct(%r, %r)' % kv for kv in strings), 'Translation'))
    return path


def main():
    work = os.path.join(ROOT, 'build', 'launcher')
    src = os.path.join(work, 'src')
    shutil.rmtree(work, ignore_errors=True)
    skip = shutil.ignore_patterns('__pycache__', 'tests', 'blender', 'HarvestMoonBTN-Launcher.exe', 'HarvestMoonBTN-Launcher-Linux')   # blender: the experimental map-editing tools, docs/MAP-EDITING.md
    shutil.copytree(os.path.join(ROOT, 'tools'), os.path.join(src, 'tools'), ignore=skip)
    shutil.copytree(os.path.join(ROOT, 'runtime'), os.path.join(src, 'runtime'), ignore=skip)
    shutil.copytree(TPL, os.path.join(src, 'dist-template'), ignore=skip)
    shutil.copy2(os.path.join(ROOT, 'build.py'), src)
    shutil.copy2(os.path.join(ROOT, 'LICENSE'), src)      # MIT: its notice goes with every copy of the code
    hidden = [arg for m in script_imports() for arg in ('--hidden-import', m)]
    os.makedirs(work, exist_ok=True)
    info = ['--version-file', version_file(work)] if os.name == 'nt' else []
    # macOS: a .app is a folder (--onedir), kept out of dist-template; its icon needs Pillow to be converted
    dist = os.path.join(ROOT, 'build', 'launcher-app') if IS_MAC else TPL
    icon = ['--icon', os.path.join(TPL, 'launcher-assets', 'icon.png' if IS_MAC else 'icon.ico')]
    if IS_MAC and not importlib.util.find_spec('PIL'):
        icon = []
    subprocess.check_call([sys.executable, '-m', 'PyInstaller', '--noconfirm', '--onedir' if IS_MAC else '--onefile',
                           '--windowed', '--name', NAME, *hidden, *info, *icon,
                           '--add-data', src + os.pathsep + 'src', '--distpath', dist, '--workpath', work,
                           '--specpath', work, os.path.join(TPL, 'launcher.pyw')])
    print('built', os.path.join(dist, NAME + ('.exe' if os.name == 'nt' else '.app' if IS_MAC else '')))


if __name__ == '__main__':
    main()
