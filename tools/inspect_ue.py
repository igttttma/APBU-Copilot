import ctypes
import struct
import sys

kernel32 = ctypes.windll.kernel32
psapi = ctypes.windll.psapi

def find_pid(name="TrashJet-Win64-Shipping.exe"):
    import subprocess
    out = subprocess.check_output(
        ["powershell", "-NoProfile", "-Command",
         "(Get-Process -Name 'TrashJet-Win64-Shipping' -ErrorAction SilentlyContinue | Select-Object -First 1).Id"],
        text=True
    ).strip()
    return int(out) if out else None

class UEReader:
    def __init__(self, pid):
        self.h = kernel32.OpenProcess(0x0410, False, pid)
        if not self.h:
            raise RuntimeError(f"OpenProcess failed for PID {pid}")
        hmods = (ctypes.c_void_p * 1)()
        cb = ctypes.c_ulong()
        psapi.EnumProcessModules(self.h, ctypes.byref(hmods), ctypes.sizeof(hmods), ctypes.byref(cb))
        self.base = hmods[0]
        self.blocks = self._load_fnames()

    def rpm(self, addr, size):
        if not addr or addr < 0x10000 or addr > 0x7FFFFFFFFFFF:
            return b""
        buf = ctypes.create_string_buffer(size)
        r = ctypes.c_size_t()
        if kernel32.ReadProcessMemory(self.h, ctypes.c_void_p(addr), buf, size, ctypes.byref(r)):
            return buf.raw[:r.value]
        return b""

    def u32(self, addr):
        b = self.rpm(addr, 4)
        return struct.unpack("<I", b)[0] if len(b) == 4 else 0

    def i32(self, addr):
        b = self.rpm(addr, 4)
        return struct.unpack("<i", b)[0] if len(b) == 4 else 0

    def u64(self, addr):
        b = self.rpm(addr, 8)
        return struct.unpack("<Q", b)[0] if len(b) == 8 else 0

    def _load_fnames(self):
        gnames = self.base + 0x09A491C0
        cur_blk, cur_cur = struct.unpack("<II", self.rpm(gnames + 8, 8))
        blk_ptrs = struct.unpack(f"<{cur_blk+1}Q", self.rpm(gnames + 16, (cur_blk + 1) * 8))
        return [self.rpm(p, cur_cur if i == cur_blk else 0x20000) for i, p in enumerate(blk_ptrs)]

    def get_fname(self, comp_idx):
        if comp_idx < 0:
            return ""
        blk = comp_idx >> 16
        off = (comp_idx & 0xFFFF) * 2
        if blk >= len(self.blocks) or off + 2 > len(self.blocks[blk]):
            return ""
        hdr = struct.unpack_from("<H", self.blocks[blk], off)[0]
        is_wide = hdr & 1
        length = hdr >> 6
        if length == 0 or length > 1024:
            return ""
        blen = length * (2 if is_wide else 1)
        raw = self.blocks[blk][off+2 : off+2+blen]
        return raw.decode("utf-16le" if is_wide else "ascii", "ignore")

    def get_name(self, optr):
        hdr = self.rpm(optr, 0x28)
        if len(hdr) < 0x28:
            return ""
        fidx, fnum = struct.unpack_from("<ii", hdr, 0x18)
        n = self.get_fname(fidx)
        return f"{n}_{fnum-1}" if fnum > 0 else n

    def iter_objects(self):
        gobj_raw = self.rpm(self.base + 0x09B171C0, 24)
        objs_ptr, num_el, max_el, num_ch, max_ch = struct.unpack("<Qiiii", gobj_raw)
        ch_ptrs = struct.unpack(f"<{num_ch}Q", self.rpm(objs_ptr, num_ch * 8))
        for ci, cptr in enumerate(ch_ptrs):
            cnt = min(65536, num_el - ci * 65536)
            chunk = self.rpm(cptr, cnt * 24)
            for i in range(cnt):
                optr = struct.unpack_from("<Q", chunk, i * 24 + 8)[0]
                if 0x10000 < optr < 0x7FFFFFFFFFFF:
                    yield optr

    def dump_class_props(self, cls_ptr, title):
        print(f"\n=== CLASS {title} @ 0x{cls_ptr:X} ===")
        # First probe FField layout on first prop
        prop = self.u64(cls_ptr + 0x50)
        if not prop:
            print("  (no ChildProperties)")
            return
        # Detect FField::Next, NamePrivate, Offset_Internal
        # Standard UE5 FField:
        # +0x00 vtable, +0x08 ClassPrivate, +0x10 Owner, +0x18 Next (or +0x20), +0x20 NamePrivate (or +0x28)
        # Let's print first prop's fields if title == "__PROBE__"
        if title == "__PROBE__":
            pmem = self.rpm(prop, 0x70)
            for off in range(0, 0x60, 8):
                q = struct.unpack_from("<Q", pmem, off)[0]
                i0, i1 = struct.unpack_from("<ii", pmem, off)
                fn0 = self.get_fname(i0) if 0 <= i0 < 0x2000000 else ""
                print(f"  +0x{off:02X}: 0x{q:016X}  i32=({i0},{i1})  fn0='{fn0}'")
            fc = struct.unpack_from("<Q", pmem, 0x08)[0]
            print(f"  FFieldClass@+0x08 Name: '{self.get_fname(self.i32(fc))}'")
            return

        cur = prop
        count = 0
        while cur and count < 300:
            pmem = self.rpm(cur, 0x80)
            if len(pmem) < 0x50:
                break
            fc = struct.unpack_from("<Q", pmem, 0x08)[0]
            cname = self.get_fname(self.i32(fc))
            if not cname:
                cname = self.get_fname(self.i32(fc + 8))
            nxt = struct.unpack_from("<Q", pmem, 0x18)[0]
            fidx = struct.unpack_from("<i", pmem, 0x20)[0]
            elem_sz = struct.unpack_from("<i", pmem, 0x34)[0]
            off_int = struct.unpack_from("<i", pmem, 0x44)[0]
            pname = self.get_fname(fidx)
            extra = ""
            if cname == "BoolProperty" and len(pmem) >= 0x78:
                # UE5 FBoolProperty: FieldSize(+0x70), ByteOffset(+0x71), ByteMask(+0x72), FieldMask(+0x73)
                fs, bo, bm, fm = struct.unpack_from("<BBBB", pmem, 0x70)
                extra = f" (bool: byteOff={bo}, byteMask=0x{bm:02X}, fieldMask=0x{fm:02X})"
            print(f"  +0x{off_int:04X} (sz={elem_sz:3d}) [{cname:16s}] {pname}{extra}")
            cur = nxt
            count += 1

    def close(self):
        kernel32.CloseHandle(self.h)

if __name__ == "__main__":
    pid = find_pid()
    print(f"PID: {pid}")
    ue = UEReader(pid)
    classes = {}
    for optr in ue.iter_objects():
        hdr = ue.rpm(optr, 0x28)
        if len(hdr) < 0x28: continue
        cls = struct.unpack_from("<Q", hdr, 0x10)[0]
        if ue.get_name(cls) == "Class":
            classes[ue.get_name(optr)] = optr

    targets = sys.argv[1:] if len(sys.argv) > 1 else [
        "TJCrew", "TJCharacterBase", "TJPlayerController",
        "CameraComponent", "SceneComponent", "PrimitiveComponent",
        "Character", "Pawn", "PlayerController", "PlayerCameraManager"
    ]
    for t in targets:
        if t in classes:
            ue.dump_class_props(classes[t], t)
        else:
            print(f"\n[!] Class {t} not found")
    ue.close()
