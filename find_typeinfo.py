import os
from elftools.elf.elffile import ELFFile
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM

SO_PATH = "libil2cpp.so"
RVA = 0xa0ce63c  # RVA get_main() dari dump.cs

def get_file_offset(f, rva):
    try:
        elf = ELFFile(f)
        for seg in elf.iter_segments():
            if seg['p_type'] == 'PT_LOAD':
                vaddr = seg['p_vaddr']
                memsz = seg['p_memsz']
                if vaddr <= rva < vaddr + memsz:
                    return rva - vaddr + seg['p_offset']
    except Exception as e:
        print(f"[!] Info ELF header: {e}")
    return None

with open(SO_PATH, "rb") as f:
    file_size = os.path.getsize(SO_PATH)
    offset = get_file_offset(f, RVA)

    # Jika hasil memory dump mentah, kadang RVA == file offset
    if offset is None or offset >= file_size:
        print("[*] Menggunakan RVA langsung sebagai file offset...")
        offset = RVA

    if offset >= file_size:
        print(f"[-] Offset 0x{offset:x} melebihi ukuran file (0x{file_size:x}).")
        exit(1)

    f.seek(offset)
    code = f.read(400)  # Baca 40 instruksi pertama (160 bytes)

md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
print(f"[+] Disassembly di RVA 0x{RVA:x} (File Offset: 0x{offset:x}):\n")

adrp_regs = {}
for insn in md.disasm(code, RVA):
    print(f"0x{insn.address:x}:\t{insn.mnemonic}\t{insn.op_str}")
    
    # Otomatis hitung hasil ADRP + LDR
    if insn.mnemonic == "adrp":
        parts = insn.op_str.split(",")
        reg = parts[0].strip()
        page_addr = int(parts[1].strip().replace("#", ""), 16)
        adrp_regs[reg] = page_addr
    elif insn.mnemonic == "ldr" and "[" in insn.op_str:
        # Contoh: x8, [x8, #0x340]
        inside = insn.op_str.split("[")[1].split("]")[0]
        if "," in inside:
            base_reg, imm = [x.strip() for x in inside.split(",")]
            if base_reg in adrp_regs and imm.startswith("#"):
                final_rva = adrp_regs[base_reg] + int(imm.replace("#", ""), 16)
                print(f"   ---> [TERDETEKSI] Kandidat TypeInfo RVA: 0x{final_rva:x}")
