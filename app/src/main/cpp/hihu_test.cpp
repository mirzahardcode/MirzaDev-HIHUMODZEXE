// ============================================================================
// hihu_test.cpp — Weapon Chain & Silent Aim Field Tester
// ============================================================================
// Tujuan: verifikasi offset chain dari libsocket_decrypted.so masih valid di OB55
// Chain (dari aim_silent_thread): obj = *(local+0xe58) valid ? itu : *(local+0xe50)
//   ^ 0xe58 dan 0xe50 itu ALTERNATIF dari objek yang sama, BUKAN berantai.
// Fields di obj: +0x40 (Vec3, ditulis cheat), +0x4c (Vec3, dibaca cheat),
//                +0xd0 (Vec3, ditulis cheat), +0x71 (byte flag varian inline)
// ============================================================================

#include <iostream>
#include <fstream>
#include <string>
#include <vector>
#include <cstring>
#include <cstdint>
#include <cerrno>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <unistd.h>
#include <fcntl.h>
#include <sys/uio.h>
#include <dirent.h>
#include <ctime>

static bool POLL_MODE = false;  // argv[2] == "poll" -> sampling terus 15 detik, bukan snapshot sekali
static bool FIREPROBE_MODE = false;  // argv[2] == "fireprobe" -> sampling kandidat bool is_firing di Player
static bool BONEPROBE_MODE = false;  // argv[2] == "boneprobe" -> print langkah hierarchy walk tulang
static bool FACADEPROBE_MODE = false;  // argv[2] == "facadeprobe" -> scan kandidat slot TypeInfo OB56, print nama klass tiap slot
static bool STATEPROBE_MODE = false;   // argv[2] == "stateprobe" -> sampling state Player (hp/IsDead/zeppelin/bitmask visible), print perubahan

constexpr uintptr_t RVA_GAME_FACADE_TYPEINFO = 0xa598298;
constexpr uintptr_t OFFSET_STATIC_FIELDS     = 0xB8;
constexpr uintptr_t MIN_USER_ADDR_64         = 0x1000000000ULL;

struct Vector3 { float x, y, z; };

// ---------------------------------------------------------------------------
// Low-level memory I/O
// ---------------------------------------------------------------------------
inline uintptr_t mask_ptr(uintptr_t p) { return p & 0x00FFFFFFFFFFFFFFULL; }

inline bool is_valid_ptr(uintptr_t ptr) {
    // Ala daemon libsocket: (ptr >> 28) != 0 && ptr >= 0, plus masking tag TBI.
    uintptr_t p = mask_ptr(ptr);
    return p != 0 && (p >> 28) != 0 && static_cast<int64_t>(p) >= 0 &&
           p != 0x7000000038ULL && p != 0x7000000028ULL && p != 0x7000000018ULL;
}

bool read_bytes(int pid, uintptr_t remote_addr, void* local_buf, size_t size) {
    if (pid <= 0 || size == 0 || !is_valid_ptr(remote_addr) || local_buf == nullptr) return false;
    size_t bytes_read = 0;
    while (bytes_read < size) {
        struct iovec local_iov { static_cast<uint8_t*>(local_buf) + bytes_read, size - bytes_read };
        struct iovec remote_iov { reinterpret_cast<void*>(remote_addr + bytes_read), size - bytes_read };
        ssize_t nread = process_vm_readv(pid, &local_iov, 1, &remote_iov, 1, 0);
        if (nread < 0) { if (errno == EINTR) continue; return false; }
        if (nread <= 0) return false;
        bytes_read += static_cast<size_t>(nread);
    }
    return true;
}

template <typename T> bool try_read(int pid, uintptr_t address, T& out_val) {
    return read_bytes(pid, address, &out_val, sizeof(T));
}
uintptr_t read_pointer(int pid, uintptr_t address) {
    uintptr_t p = 0;
    try_read(pid, address, p);
    return mask_ptr(p);
}

// ---------------------------------------------------------------------------
// Process helpers
// ---------------------------------------------------------------------------
bool process_matches_package(int pid, const std::string& pkg) {
    if (pid <= 0) return false;
    std::ifstream f("/proc/" + std::to_string(pid) + "/cmdline", std::ios::binary);
    if (!f.is_open()) return false;
    std::string cmd;
    std::getline(f, cmd, '\0');
    return cmd == pkg;
}

int get_pid_by_package(const std::string& pkg) {
    DIR* dir = opendir("/proc");
    if (!dir) return -1;
    int found = -1;
    struct dirent* e;
    while ((e = readdir(dir)) != nullptr) {
        if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
        int pid = std::atoi(e->d_name);
        if (process_matches_package(pid, pkg)) { found = pid; break; }
    }
    closedir(dir);
    return found;
}

uintptr_t get_module_base(int pid, const std::string& module_name) {
    std::ifstream maps("/proc/" + std::to_string(pid) + "/maps");
    if (!maps.is_open()) return 0;
    std::string line;
    uintptr_t base_addr = 0;
    while (std::getline(maps, line)) {
        if (line.find(module_name) == std::string::npos) continue;
        if (line.find("r--p 00000000") == std::string::npos) continue;
        size_t dash = line.find('-');
        if (dash == std::string::npos) continue;
        base_addr = std::strtoull(line.substr(0, dash).c_str(), nullptr, 16);
        // SENGAJA ambil yang TERAKHIR (perilaku kode lama, terbukti jalan):
        // di device ini ada >1 mapping offset-0 yang match substring nama module;
        // yang pertama TIDAK selalu mapping utama libil2cpp.
    }
    return base_addr;
}

uintptr_t resolve_game_facade_static(int pid, uintptr_t base) {
    // Rantai yang TERBUKTI dari .cctor GameFacade (dump.cs, lib versi ini):
    //   x20 = *(slot 0xa872380);  x8 = *x20;  static = *(x8 + 0xB8)
    //   lalu store ke [static + fieldOffset] (cocok satu-satu sama dump.cs).
    // Jadi slot berisi POINTER KE variabel Il2CppClass* — perlu double-deref.
    // (Kode lama lo udah bener di sini; interpretasi "langsung class" itu salah.)
    uintptr_t slot = base + RVA_GAME_FACADE_TYPEINFO;
    uintptr_t p1 = read_pointer(pid, slot);
    std::cout << "  [facade] slot 0x" << std::hex << slot << " -> p1=0x" << p1 << std::dec
              << (is_valid_ptr(p1) ? " (valid)" : " (INVALID) <- slot kosong? class belum init (belum masuk match?)\n");
    if (!is_valid_ptr(p1)) return 0;
    uintptr_t k1 = read_pointer(pid, p1);
    std::cout << "  [facade] *p1 (klass) = 0x" << std::hex << k1 << std::dec
              << (is_valid_ptr(k1) ? " (valid)" : " (invalid)") << "\n";
    if (is_valid_ptr(k1)) {
        uintptr_t staticB = read_pointer(pid, k1 + OFFSET_STATIC_FIELDS);
        std::cout << "  [facade] B (utama): *(klass+0xB8) = 0x" << std::hex << staticB << std::dec
                  << (is_valid_ptr(staticB) ? " (valid)" : " (INVALID)") << "\n";
        if (is_valid_ptr(staticB)) return staticB;
    }
    // Fallback A: p1 langsung class (buat versi lain yang slot-nya direct).
    uintptr_t staticA = read_pointer(pid, p1 + OFFSET_STATIC_FIELDS);
    std::cout << "  [facade] A (fallback): *(p1+0xB8) = 0x" << std::hex << staticA << std::dec
              << (is_valid_ptr(staticA) ? " (valid)" : " (invalid)") << "\n";
    if (is_valid_ptr(staticA)) return staticA;
    return 0;
}

std::string get_object_class_name(int pid, uintptr_t obj_ptr) {
    if (!is_valid_ptr(obj_ptr)) return "";
    uintptr_t klass = read_pointer(pid, obj_ptr);
    if (!is_valid_ptr(klass)) return "";
    uintptr_t name_ptr = read_pointer(pid, klass + 0x10);
    if (!is_valid_ptr(name_ptr)) return "";
    char buf[64]{};
    if (!read_bytes(pid, name_ptr, buf, 63)) return "";
    return std::string(buf);
}

std::string read_il2cpp_string(int pid, uintptr_t str_ptr) {
    if (!is_valid_ptr(str_ptr)) return "";
    int32_t len = 0;
    if (!try_read(pid, str_ptr + 0x10, len) || len <= 0 || len > 128) return "";
    std::vector<uint16_t> buf(len, 0);
    if (!read_bytes(pid, str_ptr + 0x14, buf.data(), len * 2)) return "";
    std::string out;
    for (int i = 0; i < len; i++) {
        if (buf[i] >= 32 && buf[i] < 127) out.push_back((char)buf[i]);
    }
    return out;
}

bool try_get_player_pos(int pid, uintptr_t ent_ptr, Vector3& out) {
    uintptr_t tr_m = read_pointer(pid, ent_ptr + 0x58); if (!is_valid_ptr(tr_m)) return false;
    uintptr_t tr_n = read_pointer(pid, tr_m + 0x10); if (!is_valid_ptr(tr_n)) return false;
    uintptr_t mat_p = read_pointer(pid, tr_n + 0x38); if (!is_valid_ptr(mat_p)) return false;
    if (!try_read(pid, mat_p + 0x90, out)) return false;
    return !(out.x == 0.0f && out.y == 0.0f && out.z == 0.0f) &&
           std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
}

// ---------------------------------------------------------------------------
// TEST: weapon chain (FIXED — sesuai aim_silent_thread di libsocket_decrypted)
//   obj = *(local+0xe58) valid ? itu : *(local+0xe50)   // ALTERNATIF, bukan berantai
//   field di obj: +0x40 Vec3 (ditulis cheat), +0x4c Vec3 (dibaca cheat),
//                 +0xd0 Vec3 (ditulis cheat), +0x71 byte flag (varian inline)
// ---------------------------------------------------------------------------
static bool vec_ok(const Vector3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) &&
           !(v.x == 0.0f && v.y == 0.0f && v.z == 0.0f);
}

static float vec_delta(const Vector3& a, const Vector3& b) {
    float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

struct AimFields { Vector3 v40{}, v4c{}, vd0{}; uint8_t flag71 = 0; bool ok40 = false, ok4c = false, okd0 = false, ok71 = false; };

static AimFields read_aim_fields(int pid, uintptr_t obj) {
    AimFields f;
    f.ok40 = try_read(pid, obj + 0x40, f.v40);
    f.ok4c = try_read(pid, obj + 0x4c, f.v4c);
    f.okd0 = try_read(pid, obj + 0xd0, f.vd0);
    f.ok71 = try_read(pid, obj + 0x71, f.flag71);
    return f;
}

static void print_aim_fields(const char* tag, const AimFields& f) {
    auto pv = [](const char* n, bool ok, const Vector3& v) {
        std::cout << "    " << n << (ok ? "" : " [READ FAIL]")
                  << "  (" << v.x << ", " << v.y << ", " << v.z << ")"
                  << (ok && vec_ok(v) ? " [OK]" : " [ZERO/NAN]") << "\n";
    };
    std::cout << "  [" << tag << "]\n";
    pv("+0x40", f.ok40, f.v40);
    pv("+0x4c", f.ok4c, f.v4c);
    pv("+0xd0", f.okd0, f.vd0);
    std::cout << "    +0x71  byte = " << (int)f.flag71 << (f.ok71 ? "" : " [READ FAIL]") << "\n";
}

void test_weapon_chain(int pid, uintptr_t local_ent, const std::string& local_name) {
    std::cout << "\n========================================\n";
    std::cout << "[WEAPON CHAIN TEST] LocalPlayer: " << local_name
              << " @ 0x" << std::hex << local_ent << std::dec << "\n";
    std::cout << "========================================\n";

    // --- Step 1+2 (FIXED): 0xe58 dan 0xe50 adalah alternatif dari local yang sama ---
    uintptr_t via_e58 = read_pointer(pid, local_ent + 0xf28);
    uintptr_t via_e50 = read_pointer(pid, local_ent + 0xf20);
    std::cout << "[1] local+0xe58        = 0x" << std::hex << via_e58
              << (is_valid_ptr(via_e58) ? " (valid)" : " (invalid)")
              << "  class=\"" << (is_valid_ptr(via_e58) ? get_object_class_name(pid, via_e58) : std::string()) << "\""
              << std::dec << "\n";
    std::cout << "[2] local+0xe50        = 0x" << std::hex << via_e50
              << (is_valid_ptr(via_e50) ? " (valid)" : " (invalid)")
              << "  class=\"" << (is_valid_ptr(via_e50) ? get_object_class_name(pid, via_e50) : std::string()) << "\""
              << std::dec << "\n";

    uintptr_t weapon = is_valid_ptr(via_e58) ? via_e58 : via_e50;
    if (!is_valid_ptr(weapon)) {
        std::cout << "[-] STOP: keduanya invalid. Offset +0xe58/+0xe50 di OB55 mungkin udah geser,\n"
                     "    atau local_ent dari dict ini bukan objek yang sama dengan local versi daemon.\n";
        return;
    }
    std::cout << "    -> aim object = 0x" << std::hex << weapon << std::dec
              << (weapon == via_e58 ? " (via 0xe58, jalur utama daemon)" : " (via 0xe50, fallback daemon)") << "\n";

    // --- Step 3: dump field daemon + tes perilaku gerak kamera ---
    std::cout << "\n[D] Isi field di aim object (0x" << std::hex << weapon << std::dec << "):\n";
    AimFields before = read_aim_fields(pid, weapon);
    print_aim_fields("SEBELUM", before);

    if (POLL_MODE) {
        // Hipotesis: +0xd0 cuma keisi sesaat pas nembak/ngunci target, lalu dibersihin game.
        // Sampling 5ms selama 15 detik buat nangkep spike transien itu.
        std::cout << "\n    [POLL] 15 detik: ADS + tembak terus / arahkan ke bot, gerakkan kamera.\n";
        timespec t0{};
        clock_gettime(CLOCK_MONOTONIC, &t0);
        int samples = 0, d0_nonzero = 0, printed = 0, d0_changes = 0, v40_changes = 0;
        float maxlen_d0 = 0.0f;
        Vector3 maxvec{}, last_d0{}, last_v40{};
        bool have_last = false, have_last40 = false;
        while (true) {
            AimFields f = read_aim_fields(pid, weapon);
            samples++;
            float len_d0 = std::sqrt(f.vd0.x * f.vd0.x + f.vd0.y * f.vd0.y + f.vd0.z * f.vd0.z);
            bool d0_zero = (len_d0 < 0.01f);
            if (!d0_zero) {
                d0_nonzero++;
                if (len_d0 > maxlen_d0) { maxlen_d0 = len_d0; maxvec = f.vd0; }
            }
            // Cetak setiap PERUBAHAN nilai +0xd0 (bukan cuma nol->hidup), maks 40x.
            if (have_last && (std::fabs(f.vd0.x - last_d0.x) > 0.01f || std::fabs(f.vd0.y - last_d0.y) > 0.01f || std::fabs(f.vd0.z - last_d0.z) > 0.01f)) {
                d0_changes++;
                if (printed < 40) {
                    std::cout << "    [POLL] +0xd0 BERUBAH: (" << f.vd0.x << ", " << f.vd0.y << ", " << f.vd0.z
                              << ") len=" << len_d0
                              << " | +0x40=(" << f.v40.x << "," << f.v40.y << "," << f.v40.z << ")"
                              << " | +0x4c=(" << f.v4c.x << "," << f.v4c.y << "," << f.v4c.z << ")"
                              << " | +0x71=" << (int)f.flag71 << "\n";
                    printed++;
                }
            }
            // Lacak juga perubahan +0x40 (arah kamera): momen cheat menimpa field ini
            // akan kelihatan sebagai perubahan +0x40 TANPA kamera digerakkan.
            if (have_last40 && vec_delta(f.v40, last_v40) > 0.02f) {
                v40_changes++;
                timespec now2{};
                clock_gettime(CLOCK_MONOTONIC, &now2);
                double el2 = (now2.tv_sec - t0.tv_sec) + (now2.tv_nsec - t0.tv_nsec) / 1e9;
                if (printed < 40) {
                    std::cout << "    [POLL t=" << el2 << "s] +0x40 BERUBAH: (" << f.v40.x << ", " << f.v40.y << ", " << f.v40.z << ")"
                              << " | +0xd0=(" << f.vd0.x << "," << f.vd0.y << "," << f.vd0.z << ")"
                              << " | +0x71=" << (int)f.flag71 << "\n";
                    printed++;
                }
            }
            last_v40 = f.v40;
            have_last40 = true;
            last_d0 = f.vd0;
            have_last = true;
            timespec now{};
            clock_gettime(CLOCK_MONOTONIC, &now);
            double elapsed = (now.tv_sec - t0.tv_sec) + (now.tv_nsec - t0.tv_nsec) / 1e9;
            if (elapsed >= 15.0) break;
            struct timespec ts{0, 5000000};  // 5 ms
            nanosleep(&ts, nullptr);
        }
        std::cout << "  [POLL SUMMARY] samples=" << samples
                  << " d0_nonzero=" << d0_nonzero
                  << " d0_changes=" << d0_changes
                  << " v40_changes=" << v40_changes
                  << " maxlen_d0=" << maxlen_d0
                  << " maxvec=(" << maxvec.x << "," << maxvec.y << "," << maxvec.z << ")\n";
        std::cout << "    Baca sendirian: d0_changes=0 berarti +0xd0 statis/token selalu-on;\n"
                     "    berubah pas nembak/ADS = field itu memang ditulis game saat itu.\n";
        return;
    }

    std::cout << "\n    >>> Gerakkan kamera di game (putar kiri/kanan), lalu tekan Enter di sini.\n";
    std::string line;
    std::getline(std::cin, line);

    AimFields after = read_aim_fields(pid, weapon);
    print_aim_fields("SESUDAH gerak kamera", after);
    std::cout << "  [DIFF]\n"
              << "    +0x40 |delta| = " << vec_delta(before.v40, after.v40) << "\n"
              << "    +0x4c |delta| = " << vec_delta(before.v4c, after.v4c) << "\n"
              << "    +0xd0 |delta| = " << vec_delta(before.vd0, after.vd0) << "\n"
              << "    +0x71  " << (int)before.flag71 << " -> " << (int)after.flag71 << "\n"
              << "    Interpretasi: field yang berubah ngikutin rotasi kamera = kandidat field arah tembak.\n";
}

// ---------------------------------------------------------------------------
// Scan bentuk-field: cari pointer di local_ent yang targetnya punya Vec3 hidup
// di +0x40 DAN +0x4c DAN +0xd0 (bentuk khas aim object daemon)
// ---------------------------------------------------------------------------
void scan_local_for_weapons(int pid, uintptr_t local_ent) {
    std::cout << "\n[SCAN] Wide scan (0x100-0x2500) — kandidat aim-object bentuk field daemon (+0x40/+0x4c/+0xd0 Vec3 hidup):\n";
    int hits = 0;
    for (uintptr_t off = 0x100; off <= 0x2500; off += 8) {
        uintptr_t ptr = read_pointer(pid, local_ent + off);
        if (!is_valid_ptr(ptr)) continue;
        Vector3 v40{}, v4c{}, vd0{};
        if (!try_read(pid, ptr + 0x40, v40) || !try_read(pid, ptr + 0x4c, v4c) || !try_read(pid, ptr + 0xd0, vd0)) continue;
        if (!vec_ok(v40) || !vec_ok(v4c)) continue;
        // Saring false-positive denormal (data pointer kebaca float ~1e-43):
        // +0x40 harus vektor satuan (panjang 0.5..2), +0x4c harus posisi dunia (panjang > 1).
        float len40 = std::sqrt(v40.x * v40.x + v40.y * v40.y + v40.z * v40.z);
        float len4c = std::sqrt(v4c.x * v4c.x + v4c.y * v4c.y + v4c.z * v4c.z);
        if (!(len40 >= 0.5f && len40 <= 2.0f)) continue;
        if (!(len4c > 1.0f && len4c < 1e7f)) continue;
        if (!std::isfinite(vd0.x) || !std::isfinite(vd0.y) || !std::isfinite(vd0.z)) continue;
        std::cout << "  local+0x" << std::hex << off << std::dec
                  << " -> 0x" << std::hex << ptr << std::dec
                  << " class=\"" << get_object_class_name(pid, ptr) << "\""
                  << "  +0x40=(" << v40.x << "," << v40.y << "," << v40.z << ")"
                  << " +0x4c=(" << v4c.x << "," << v4c.y << "," << v4c.z << ")"
                  << " +0xd0=(" << vd0.x << "," << vd0.y << "," << vd0.z << ")"
                  << "  <-- CANDIDATE AIM OBJECT\n";
        hits++;
    }
    std::cout << "[SCAN] Total hits: " << hits << "\n";
}

// ---------------------------------------------------------------------------
// FACADEPROBE (OB56): kandidat slot TypeInfo dari pattern-scan binary OB56
// (ANALYSIS.md UPDATE 10). Buat tiap slot: p1=*(base+slot), lalu coba dua
// interpretasi klass: B = *p1 (double-deref, pola OB55 terbukti), A = p1 langsung.
// Nama klass dibaca dari klass+0x10. Yang namanya "GameFacade" = pemenang.
// ---------------------------------------------------------------------------
static std::string klass_name_at(int pid, uintptr_t klass) {
    if (!is_valid_ptr(klass)) return "";
    uintptr_t name_ptr = read_pointer(pid, klass + 0x10);
    if (!is_valid_ptr(name_ptr)) return "";
    char buf[128]{};
    if (!read_bytes(pid, name_ptr, buf, 127)) return "";
    return std::string(buf);
}

static void run_facadeprobe(int pid, uintptr_t base) {
    static const uintptr_t kCandidates[] = {
        0xa598298, 0xa5991d0, 0xa59da70, 0xa5e4338, 0xa6c80a0,
        0xa59d0c8, 0xa5bb070, 0xa5988e8, 0xa5c8550, 0xa634728,
        0xa59daa0, 0xa599f90, 0xa691208,
        0xa872380, // kontrol OB55
    };
    for (uintptr_t rva : kCandidates) {
        uintptr_t slot = base + rva;
        uintptr_t p1 = read_pointer(pid, slot);
        std::cout << "slot RVA 0x" << std::hex << rva << " addr=0x" << slot
                  << " p1=0x" << p1 << std::dec;
        if (!is_valid_ptr(p1)) { std::cout << " (p1 invalid)\n"; continue; }
        uintptr_t k1 = read_pointer(pid, p1);
        std::string nameB = klass_name_at(pid, k1);
        std::string nameA = klass_name_at(pid, p1);
        std::cout << " | B: klass=0x" << std::hex << k1 << std::dec << " name=\"" << nameB << "\"";
        if (is_valid_ptr(k1)) {
            uintptr_t st = read_pointer(pid, k1 + OFFSET_STATIC_FIELDS);
            std::cout << " static=0x" << std::hex << st << std::dec;
            if (is_valid_ptr(st)) {
                std::cout << " f0=0x" << std::hex << read_pointer(pid, st) << " f8=0x" << read_pointer(pid, st + 0x8) << std::dec;
            }
        }
        std::cout << " | A: name=\"" << nameA << "\"";
        if (nameB == "GameFacade" || nameA == "GameFacade") std::cout << "  <<< MATCH GameFacade";
        std::cout << "\n";
    }
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------
int main(int argc, char** argv) {
    std::string pkg = (argc > 1) ? argv[1] : "com.dts.freefiremax";
    POLL_MODE = (argc > 2 && std::string(argv[2]) == "poll");
    FIREPROBE_MODE = (argc > 2 && std::string(argv[2]) == "fireprobe");
    BONEPROBE_MODE = (argc > 2 && std::string(argv[2]) == "boneprobe");
    FACADEPROBE_MODE = (argc > 2 && std::string(argv[2]) == "facadeprobe");
    STATEPROBE_MODE = (argc > 2 && std::string(argv[2]) == "stateprobe");

    int pid = get_pid_by_package(pkg);
    if (pid <= 0) {
        std::cout << "[-] Game '" << pkg << "' gak jalan.\n";
        return 1;
    }
    std::cout << "[+] PID: " << pid << "\n";

    uintptr_t base = get_module_base(pid, "libil2cpp.so");
    if (!base) {
        std::cout << "[-] Gagal dapet base libil2cpp.so. Jalanin pakai su!\n";
        return 1;
    }
    std::cout << "[+] Base libil2cpp.so: 0x" << std::hex << base << std::dec << "\n";

    if (FACADEPROBE_MODE) {
        run_facadeprobe(pid, base);
        return 0;
    }

    uintptr_t gf_static = resolve_game_facade_static(pid, base);
    if (!gf_static) {
        std::cout << "[-] GameFacade static gagal.\n";
        return 1;
    }

    uintptr_t match_game = read_pointer(pid, gf_static + 0x8);
    if (!is_valid_ptr(match_game)) match_game = read_pointer(pid, gf_static + 0x0);
    if (!is_valid_ptr(match_game)) {
        std::cout << "[-] MatchGame null. Masuk match dulu (Training Ground).\n";
        return 1;
    }
    std::cout << "[+] MatchGame: 0x" << std::hex << match_game << std::dec << "\n";

    uintptr_t dict_ptr = read_pointer(pid, match_game + 0xc8);
    if (!is_valid_ptr(dict_ptr)) {
        std::cout << "[-] Dict null.\n";
        return 1;
    }
    uintptr_t entries = read_pointer(pid, dict_ptr + 0x18);
    int32_t count = 0;
    if (!try_read(pid, dict_ptr + 0x20, count) || count <= 0 || count > 512) {
        std::cout << "[-] Count invalid: " << count << " (normal di luar match: dict belum keisi. Masuk Training Ground dulu.)\n";
        return 1;
    }
    std::cout << "[+] Entities: " << count << "\n";

    // Cari LocalPlayer
    uintptr_t local_ent = 0;
    std::string local_name = "UNKNOWN";
    for (int i = 0; i < count; i++) {
        uintptr_t ent = read_pointer(pid, entries + 0x20 + (i * 24) + 0x10);
        if (!is_valid_ptr(ent)) continue;
        if (get_object_class_name(pid, ent).find("Player") == std::string::npos) continue;

        uint8_t is_local = 0;
        if (!try_read(pid, ent + 0x4a0, is_local)) continue;
        if (is_local != 0) {
            local_ent = ent;
            local_name = read_il2cpp_string(pid, read_pointer(pid, ent + 0x518));
            break;
        }
    }

    if (!local_ent) {
        std::cout << "[-] LocalPlayer gak ketemu.\n";
        return 1;
    }

    if (BONEPROBE_MODE) {
        // Cari satu musuh (bukan lokal) dari dict yang sama
        uintptr_t enemy_ent = 0;
        for (int i = 0; i < count; i++) {
            uintptr_t ent = read_pointer(pid, entries + 0x20 + (i * 24) + 0x10);
            if (!is_valid_ptr(ent) || ent == local_ent) continue;
            if (get_object_class_name(pid, ent).find("Player") == std::string::npos) continue;
            uint8_t is_local = 0;
            if (!try_read(pid, ent + 0x4a0, is_local) || is_local != 0) continue;
            enemy_ent = ent;
            break;
        }
        if (!enemy_ent) { std::cout << "[-] Tidak ada musuh di dict.\n"; return 1; }
        std::cout << "[BONEPROBE] enemy @ 0x" << std::hex << enemy_ent << std::dec << "\n";

        // Referensi posisi root via jalur box ESP yang sudah terbukti: ent+0x58 -> +0x10 -> +0x38 -> +0x90
        {
            uintptr_t trm = read_pointer(pid, enemy_ent + 0x58);
            uintptr_t trn = read_pointer(pid, trm + 0x10);
            uintptr_t matp = read_pointer(pid, trn + 0x38);
            Vector3 root{};
            if (try_read(pid, matp + 0x90, root))
                std::cout << "  [ref] rootPos via +0x58 chain = (" << root.x << ", " << root.y << ", " << root.z << ")\n";
        }

        const uintptr_t zyt_offsets[] = {0x728, 0x738, 0x730, 0x790, 0x798, 0x7a8, 0x7a0, 0x760, 0x768};
        for (uintptr_t off : zyt_offsets) {
            std::cout << "\n  -- bone offset 0x" << std::hex << off << std::dec << " --\n";
            uintptr_t bone_ptr = read_pointer(pid, enemy_ent + off);
            std::cout << "     bonePtr=0x" << std::hex << bone_ptr << std::dec << " valid=" << is_valid_ptr(bone_ptr) << "\n";
            if (!is_valid_ptr(bone_ptr)) continue;
            uintptr_t native_tr = read_pointer(pid, bone_ptr + 0x10);
            std::cout << "     native(+0x10)=0x" << std::hex << native_tr << std::dec << " valid=" << is_valid_ptr(native_tr) << "\n";
            if (!is_valid_ptr(native_tr)) continue;
            // level ekstra dari call-site daemon: nodeA = *(native+0x10), hierarchy/idx dari nodeA
            uintptr_t nodeA = read_pointer(pid, native_tr + 0x10);
            std::cout << "     nodeA(native+0x10)=0x" << std::hex << nodeA << std::dec << " valid=" << is_valid_ptr(nodeA) << "\n";
            if (!is_valid_ptr(nodeA)) continue;
            native_tr = nodeA;
            uintptr_t hierarchy = read_pointer(pid, native_tr + 0x38);
            std::cout << "     hierarchy(+0x38)=0x" << std::hex << hierarchy << std::dec << " valid=" << is_valid_ptr(hierarchy) << "\n";
            if (!is_valid_ptr(hierarchy)) continue;
            uintptr_t transforms = read_pointer(pid, hierarchy + 0x18);
            uintptr_t indices = read_pointer(pid, hierarchy + 0x20);
            std::cout << "     transforms(+0x18)=0x" << std::hex << transforms << " indices(+0x20)=0x" << indices << std::dec << "\n";
            if (!is_valid_ptr(transforms) || !is_valid_ptr(indices)) continue;
            int32_t idx = -99;
            try_read(pid, native_tr + 0x40, idx);
            std::cout << "     idx(native+0x40)=" << idx << "\n";
            if (idx < 0 || idx > 512) { std::cout << "     idx tidak masuk akal -> STOP tulang ini\n"; continue; }
            float trs0[12] = {0};
            if (!read_bytes(pid, transforms + (uintptr_t)(uint32_t)idx * 0x30, trs0, sizeof(trs0))) {
                std::cout << "     TRS0 read FAIL\n"; continue;
            }
            std::cout << "     TRS0 floats: [0..2]=(" << trs0[0] << "," << trs0[1] << "," << trs0[2] << ") [3]=" << trs0[3]
                      << " quat[4..7]=(" << trs0[4] << "," << trs0[5] << "," << trs0[6] << "," << trs0[7] << ")"
                      << " [8..11]=(" << trs0[8] << "," << trs0[9] << "," << trs0[10] << "," << trs0[11] << ")\n";
            int32_t parent = -1;
            if (try_read(pid, indices + (uintptr_t)(uint32_t)idx * 4, parent))
                std::cout << "     parentIdx(indices[idx])=" << parent << "\n";
            // walk penuh (sama kayak engine) + TERAPKAN SCALE parent sebelum rotasi
            Vector3 pos{trs0[0], trs0[1], trs0[2]};
            Vector3 posNoScale = pos;
            int32_t cur = parent;
            int depth = 0;
            bool ok = true;
            for (; depth < 49 && cur >= 0; depth++) {
                float trs[12] = {0};
                if (!read_bytes(pid, transforms + (uintptr_t)(uint32_t)cur * 0x30, trs, sizeof(trs))) { ok = false; break; }
                if (off == 0x728) {
                    std::cout << "     [depth " << depth << " idx=" << cur << "] trans=(" << trs[0] << "," << trs[1] << "," << trs[2]
                              << ") scale[8..10]=(" << trs[8] << "," << trs[9] << "," << trs[10] << ") f11=" << trs[11] << "\n";
                }
                float qx = trs[4], qy = trs[5], qz = trs[6], qw = trs[7];
                // tanpa scale (pembanding)
                {
                    float x0 = posNoScale.x, y0 = posNoScale.y, z0 = posNoScale.z;
                    float m00 = 1 - 2 * (qy * qy + qz * qz), m01 = 2 * (qx * qy - qz * qw), m02 = 2 * (qx * qz + qy * qw);
                    float m10 = 2 * (qx * qy + qz * qw), m11 = 1 - 2 * (qx * qx + qz * qz), m12 = 2 * (qy * qz - qx * qw);
                    float m20 = 2 * (qx * qz - qy * qw), m21 = 2 * (qy * qz + qx * qw), m22 = 1 - 2 * (qx * qx + qy * qy);
                    posNoScale.x = m00 * x0 + m01 * y0 + m02 * z0 + trs[0];
                    posNoScale.y = m10 * x0 + m11 * y0 + m12 * z0 + trs[1];
                    posNoScale.z = m20 * x0 + m21 * y0 + m22 * z0 + trs[2];
                }
                // dengan scale: pos = R * (scale * pos) + t
                float x = pos.x * trs[8], y = pos.y * trs[9], z = pos.z * trs[10];
                float m00 = 1 - 2 * (qy * qy + qz * qz), m01 = 2 * (qx * qy - qz * qw), m02 = 2 * (qx * qz + qy * qw);
                float m10 = 2 * (qx * qy + qz * qw), m11 = 1 - 2 * (qx * qx + qz * qz), m12 = 2 * (qy * qz - qx * qw);
                float m20 = 2 * (qx * qz - qy * qw), m21 = 2 * (qy * qz + qx * qw), m22 = 1 - 2 * (qx * qx + qy * qy);
                pos.x = m00 * x + m01 * y + m02 * z + trs[0];
                pos.y = m10 * x + m11 * y + m12 * z + trs[1];
                pos.z = m20 * x + m21 * y + m22 * z + trs[2];
                int32_t nxt = -1;
                if (!try_read(pid, indices + (uintptr_t)(uint32_t)cur * 4, nxt)) { ok = false; break; }
                cur = nxt;
            }
            std::cout << "     walk depth=" << depth << " ok=" << ok
                      << " worldPos_WITHscale=(" << pos.x << ", " << pos.y << ", " << pos.z << ")"
                      << " worldPos_NOscale=(" << posNoScale.x << ", " << posNoScale.y << ", " << posNoScale.z << ")\n";
        }
        return 0;
    }

    if (STATEPROBE_MODE) {
        // Probe state Player buat filter invisible/plane: kandidat dari dump OB56 —
        // hp (chain pool ent+0x70), IsDead @0x7C, isInZeppelin @0x364, dan m_Value
        // BitArrayBoolean di {0xB70, 0xB80, 0x11F0} (ptr -> obj+0x10 uint32, mode obj+0x18).
        // Print HANYA perubahan antar sample. Skenario: toggle skill invisible char sendiri,
        // bunuh bot (hp/downed/dead), fase pesawat/parachute di match BR.
        struct ProbeState {
            uintptr_t ent = 0;
            std::string name;
            bool is_local = false;
            uint16_t hp = 0; bool hp_ok = false;
            uint8_t dead = 0, zep = 0;
            uint8_t veh = 0, fkd = 0;
            uint32_t xpose = 0;
            uint32_t bits[3] = {0, 0, 0};
            bool bits_ok[3] = {false, false, false};
            int32_t mode[3] = {0, 0, 0};
        };
        const uintptr_t cand[3] = {0xB70, 0xB80, 0x11F0};
        auto read_state = [&](ProbeState& s) {
            s.hp = 0; s.hp_ok = false;
            uintptr_t pool = read_pointer(pid, s.ent + 0x70);
            if (is_valid_ptr(pool)) {
                uintptr_t data = read_pointer(pid, pool + 0x10);
                if (is_valid_ptr(data)) {
                    uintptr_t rep0 = read_pointer(pid, data + 0x20);
                    if (is_valid_ptr(rep0)) s.hp_ok = try_read(pid, rep0 + 0x18, s.hp);
                }
            }
            try_read(pid, s.ent + 0x7c, s.dead);
            try_read(pid, s.ent + 0x364, s.zep);
            try_read(pid, s.ent + 0x578, s.veh);   // m_GetInVehicle (dump Player)
            try_read(pid, s.ent + 0xE8, s.fkd);    // IsFrozenKnockDown (dump Player)
            try_read(pid, s.ent + 0x78, s.xpose);  // posture/state word (base class)
            for (int k = 0; k < 3; k++) {
                s.bits_ok[k] = false; s.bits[k] = 0; s.mode[k] = 0;
                uintptr_t obj = read_pointer(pid, s.ent + cand[k]);
                if (!is_valid_ptr(obj)) continue;
                s.bits_ok[k] = try_read(pid, obj + 0x10, s.bits[k]);
                try_read(pid, obj + 0x18, s.mode[k]);
            }
        };
        std::vector<ProbeState> states;
        int total_samples = 120;
        if (argc > 3) { int v = std::atoi(argv[3]); if (v > 0) total_samples = v; }
        std::printf("[STATEPROBE] sampling %dx @500ms. Toggle invis skill / bunuh bot / fase pesawat sekarang.\n", total_samples);
        for (int sample = 0; sample < total_samples; sample++) {
            for (int i = 0; i < count; i++) {
                uintptr_t ent = read_pointer(pid, entries + 0x20 + (i * 24) + 0x10);
                if (!is_valid_ptr(ent)) continue;
                if (get_object_class_name(pid, ent).find("Player") == std::string::npos) continue;
                ProbeState* st = nullptr;
                for (auto& s : states) if (s.ent == ent) { st = &s; break; }
                bool fresh = false;
                if (!st) {
                    states.push_back(ProbeState{});
                    st = &states.back();
                    st->ent = ent;
                    uint8_t isl = 0;
                    try_read(pid, ent + 0x4a0, isl);
                    st->is_local = isl != 0;
                    st->name = read_il2cpp_string(pid, read_pointer(pid, ent + 0x518));
                    if (st->name.empty()) st->name = "?";
                    fresh = true;
                }
                ProbeState cur = *st;
                read_state(cur);
                if (fresh || sample == 0) {
                    std::printf("  [s%d] %s%s ent=0x%lx hp=%s%u dead=%u zep=%u veh=%u fkd=%u xpose=%u bits=%08x/%08x/%08x mode=%d/%d/%d\n",
                                sample, st->is_local ? "[LOCAL] " : "", cur.name.c_str(), (unsigned long)ent,
                                cur.hp_ok ? "" : "(fail)", cur.hp, cur.dead, cur.zep,
                                cur.veh, cur.fkd, cur.xpose,
                                cur.bits[0], cur.bits[1], cur.bits[2], cur.mode[0], cur.mode[1], cur.mode[2]);
                    *st = cur;
                    continue;
                }
                if (cur.hp_ok != st->hp_ok || cur.hp != st->hp)
                    std::printf("  [s%d] %s hp %s%u -> %s%u\n", sample, cur.name.c_str(),
                                st->hp_ok ? "" : "(fail)", st->hp, cur.hp_ok ? "" : "(fail)", cur.hp);
                if (cur.dead != st->dead)
                    std::printf("  [s%d] %s IsDead %u -> %u\n", sample, cur.name.c_str(), st->dead, cur.dead);
                if (cur.zep != st->zep)
                    std::printf("  [s%d] %s isInZeppelin %u -> %u\n", sample, cur.name.c_str(), st->zep, cur.zep);
                if (cur.veh != st->veh)
                    std::printf("  [s%d] %s m_GetInVehicle %u -> %u\n", sample, cur.name.c_str(), st->veh, cur.veh);
                if (cur.fkd != st->fkd)
                    std::printf("  [s%d] %s IsFrozenKnockDown %u -> %u\n", sample, cur.name.c_str(), st->fkd, cur.fkd);
                if (cur.xpose != st->xpose)
                    std::printf("  [s%d] %s xpose78 %u -> %u\n", sample, cur.name.c_str(), st->xpose, cur.xpose);
                for (int k = 0; k < 3; k++) {
                    if (cur.bits_ok[k] != st->bits_ok[k] || cur.bits[k] != st->bits[k] || cur.mode[k] != st->mode[k])
                        std::printf("  [s%d] %s bits0x%lx %08x -> %08x (ok %d->%d mode %d->%d)\n",
                                    sample, cur.name.c_str(), (unsigned long)cand[k],
                                    st->bits[k], cur.bits[k], st->bits_ok[k], cur.bits_ok[k], st->mode[k], cur.mode[k]);
                }
                *st = cur;
            }
            std::fflush(stdout);
            usleep(500000);
        }
        std::printf("[STATEPROBE] selesai.\n");
        return 0;
    }

    if (FIREPROBE_MODE) {
        // Hasil run sebelumnya: enam bool Player+0x57C..0x581 TIDAK toggle sama sekali pas nembak.
        // IsFiring() di Player mendelegasikan ke objek senjata (HBIBDMMOOOK via manajer +0xa0/+0xa8).
        // Jadi sekarang: diff-scan memori objek senjata — byte bool mana yang toggle pas nembak.
        constexpr size_t SCAN_SIZE = 0x900;
        uintptr_t mgr = read_pointer(pid, local_ent + 0x7c8);
        std::cout << "\n[FIREPROBE v2] mgr (local+0x748, GMOCOOEIFMK) = 0x" << std::hex << mgr << std::dec
                  << " class=\"" << get_object_class_name(pid, mgr) << "\"\n";
        uintptr_t candA = read_pointer(pid, mgr + 0xa0);  // CDMMCIIFHGM (senjata di tangan)
        uintptr_t candB = read_pointer(pid, mgr + 0xa8);  // GEJIJAMODGH
        auto describe = [&](uintptr_t c, const char* lab) {
            if (!is_valid_ptr(c)) { std::cout << "  " << lab << " = invalid\n"; return; }
            uintptr_t vt = read_pointer(pid, c);
            uintptr_t fn = read_pointer(pid, vt + 0xed8);
            std::cout << "  " << lab << " = 0x" << std::hex << c << " class=\"" << get_object_class_name(pid, c)
                      << "\" vtbl+0xed8 fn-rva=0x" << (fn >= base ? fn - base : fn) << std::dec << "\n";
        };
        describe(candA, "mgr+0xa0 (CDMMCIIFHGM)");
        describe(candB, "mgr+0xa8 (GEJIJAMODGH)");

        uintptr_t weapon = is_valid_ptr(candA) ? candA : candB;
        if (!is_valid_ptr(weapon)) { std::cout << "[-] Kandidat senjata invalid semua.\n"; return 1; }
        std::cout << "[FIREPROBE v2] diff-scan weapon @ 0x" << std::hex << weapon << std::dec
                  << " class=\"" << get_object_class_name(pid, weapon) << "\" mulai...\n";

        // Rantai is_firing OB55 (dari NGGBEDBDEPA di senjata):
        // comp = *(weapon+0x90); is_firing = *(byte*)(comp+0x20)  [kalau EnableIsFiringCache]
        uintptr_t comp = read_pointer(pid, weapon + 0x90);
        uint8_t enableCache = 0;
        try_read(pid, gf_static + 0x1aed, enableCache);  // GameFacade.EnableIsFiringCache OB56 (OB55: 0x1935)
        std::cout << "  comp (weapon+0x90, OABOHNENNOA) = 0x" << std::hex << comp << std::dec
                  << " class=\"" << get_object_class_name(pid, comp) << "\""
                  << " EnableIsFiringCache(gf_static+0x1935)=" << (int)enableCache << "\n";
        uint8_t prevCompByte = 0;
        int32_t prevState = 0;
        bool haveCompPrev = false;
        int compChanges = 0, stateChanges = 0;

        std::vector<uint8_t> prev(SCAN_SIZE, 0), cur(SCAN_SIZE, 0);
        std::vector<int> trans(SCAN_SIZE, 0);
        if (!read_bytes(pid, weapon, prev.data(), SCAN_SIZE)) { std::cout << "[-] Snapshot awal gagal.\n"; return 1; }
        std::cout << "[FIREPROBE v2] 15 detik: diam 3s -> tembak burst -> diam -> tembak lagi.\n";
        timespec t0{};
        clock_gettime(CLOCK_MONOTONIC, &t0);
        int printed = 0;
        while (true) {
            // senjata bisa keganti pas switch: re-resolve tiap sampel, reset snapshot kalau pindah
            uintptr_t wnow = is_valid_ptr(candA) ? candA : candB;
            uintptr_t w2 = read_pointer(pid, mgr + 0xa0);
            if (is_valid_ptr(w2) && w2 != wnow) {
                wnow = w2;
                if (wnow != weapon) {
                    std::cout << "  [weapon ptr berubah -> snapshot reset]\n";
                    weapon = wnow;
                    if (!read_bytes(pid, weapon, prev.data(), SCAN_SIZE)) break;
                }
            }
            if (read_bytes(pid, weapon, cur.data(), SCAN_SIZE)) {
                timespec now{};
                clock_gettime(CLOCK_MONOTONIC, &now);
                double el = (now.tv_sec - t0.tv_sec) + (now.tv_nsec - t0.tv_nsec) / 1e9;
                for (size_t i = 0; i < SCAN_SIZE; i++) {
                    if (cur[i] != prev[i] && prev[i] <= 1 && cur[i] <= 1) {
                        trans[i]++;
                        if (printed < 60) {
                            std::cout << "  [t=" << el << "s] weapon+0x" << std::hex << i << std::dec
                                      << ": " << (int)prev[i] << " -> " << (int)cur[i] << "\n";
                            printed++;
                        }
                    }
                }
                prev.swap(cur);
            }
            // Poll byte cache is_firing + state enum mentah (semua nilai, bukan cuma 0/1)
            if (is_valid_ptr(comp)) {
                uint8_t cb = 0;
                if (try_read(pid, comp + 0x20, cb)) {
                    if (haveCompPrev && cb != prevCompByte) {
                        timespec now3{};
                        clock_gettime(CLOCK_MONOTONIC, &now3);
                        double el3 = (now3.tv_sec - t0.tv_sec) + (now3.tv_nsec - t0.tv_nsec) / 1e9;
                        std::cout << "  [t=" << el3 << "s] COMP+0x20 (is_firing cache): " << (int)prevCompByte << " -> " << (int)cb << "\n";
                        compChanges++;
                    }
                    prevCompByte = cb;
                }
                int32_t st = 0;
                if (try_read(pid, weapon + 0x760, st) && haveCompPrev && st != prevState) {
                    timespec now4{};
                    clock_gettime(CLOCK_MONOTONIC, &now4);
                    double el4 = (now4.tv_sec - t0.tv_sec) + (now4.tv_nsec - t0.tv_nsec) / 1e9;
                    std::cout << "  [t=" << el4 << "s] weapon+0x760 state: " << prevState << " -> " << st << "\n";
                    stateChanges++;
                }
                if (try_read(pid, weapon + 0x760, st)) prevState = st;
                haveCompPrev = true;
            }
            timespec now{};
            clock_gettime(CLOCK_MONOTONIC, &now);
            double elapsed = (now.tv_sec - t0.tv_sec) + (now.tv_nsec - t0.tv_nsec) / 1e9;
            if (elapsed >= 15.0) break;
            struct timespec ts{0, 5000000};
            nanosleep(&ts, nullptr);
        }
        std::cout << "[FIREPROBE SUMMARY] offset bool dengan transisi terbanyak:\n";
        for (int pass = 0; pass < 10; pass++) {
            size_t best = 0; int bestn = 0;
            for (size_t i = 0; i < SCAN_SIZE; i++) if (trans[i] > bestn) { bestn = trans[i]; best = i; }
            if (bestn == 0) break;
            std::cout << "  weapon+0x" << std::hex << best << std::dec << ": " << bestn << "x\n";
            trans[best] = 0;
        }
        std::cout << "  Offset teratas yang toggle sinkron tembakan = kandidat is_firing di objek senjata.\n";
        std::cout << "[FIREPROBE SUMMARY] comp+0x20 changes=" << compChanges << " weapon+0x760 state changes=" << stateChanges << "\n";
        return 0;
    }

    // Test weapon chain
    test_weapon_chain(pid, local_ent, local_name);

    // Wide scan — buat cari kandidat weapon kalau chain gagal
    scan_local_for_weapons(pid, local_ent);

    std::cout << "\n[*] Selesai. Tekan Enter untuk close...\n";
    std::cin.get();
    return 0;
}