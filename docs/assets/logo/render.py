"""Compile kumihimo_icon.slang for the CPU with slangc and write the PNG and ICO files (Windows, Pillow)."""
import ctypes as C, pathlib, subprocess, tempfile
from PIL import Image
here = pathlib.Path(__file__).resolve().parent
dll = pathlib.Path(tempfile.mkdtemp()) / "kumihimo_icon.dll"
subprocess.run(["slangc", str(here / "kumihimo_icon.slang"), "-entry", "renderIcon", "-stage", "compute",
                "-target", "shader-sharedlib", "-O2", "-o", str(dll)], check=True)
class Params(C.Structure):
    _fields_ = [("size", C.c_uint), ("tile", C.c_uint), ("extent", C.c_float),
                ("half", C.c_float), ("gap", C.c_float)]
class Globals(C.Structure):
    _fields_ = [("params", C.POINTER(Params)), ("data", C.c_void_p), ("count", C.c_size_t)]
class Varying(C.Structure):
    _fields_ = [("start", C.c_uint * 3), ("end", C.c_uint * 3)]
main = C.CDLL(str(dll)).renderIcon
main.argtypes, main.restype = [C.POINTER(Varying), C.c_void_p, C.POINTER(Globals)], None
def render(size, tile=0, extent=1.06, half=0.086, gap=0.032):
    p, buf = Params(size, tile, extent, half, gap), (C.c_uint * (size * size))()
    g = Globals(C.pointer(p), C.addressof(buf), size * size)
    n = (size + 7) // 8
    main(C.byref(Varying((0, 0, 0), (n, n, 1))), None, C.byref(g))
    return Image.frombytes("RGBA", (size, size), bytes(buf))
if __name__ == "__main__":
    render(1024).save(here / "kumihimo-mark.png", optimize=True)
    render(1024, tile=1, extent=1.36).save(here / "kumihimo-icon.png", optimize=True)
    # Small sizes: thinner cords, wider clearance and less margin keep the weave open.
    icons = [render(s, 1, 1.36) if s > 32 else render(s, 1, 1.2, 0.078, 0.05) for s in (256, 128, 64, 48, 32, 24, 16)]
    icons[0].save(here / "kumihimo.ico", append_images=icons[1:], sizes=[i.size for i in icons])
