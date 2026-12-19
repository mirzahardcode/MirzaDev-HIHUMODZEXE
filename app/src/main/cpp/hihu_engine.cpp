#include <cfloat>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <limits>
#include <string>
#include <sys/uio.h>
#include <unistd.h>
#include <vector>
#include <algorithm>
#include <csignal>
#include <ctime>
#include <atomic>
#include <thread>
#include <fcntl.h>
#include <mutex>

// Global 2.135.1: slot GameFacade TypeInfo — dari disasm CurrentLocalPlayer @RVA 0x7800cc8:
//   adrp x19,#0xa59c000 ; ldr x19,[x19,#0xf10] -> 0xa59cf10 (India 2.136.1: 0xa598298).
constexpr uintptr_t RVA_GAME_FACADE_TYPEINFO = 0xa59cf10;
constexpr uintptr_t OFFSET_STATIC_FIELDS     = 0xB8;
constexpr uintptr_t MIN_USER_ADDR_64         = 0x1000000000ULL;

struct Vector3 { float x, y, z; float DistanceTo(const Vector3& o) const { float dx=x-o.x, dy=y-o.y, dz=z-o.z; return std::sqrt(dx*dx+dy*dy+dz*dz); } };
struct Vector2 { float x, y; };
struct Matrix4x4 { float m[4][4]; };
struct EnemyInfo { std::string name; uint16_t health; Vector3 pos; Vector3 base; float distance; uintptr_t base_ent; };

inline bool is_valid_ptr(uintptr_t ptr) {
    return ptr >= MIN_USER_ADDR_64 &&
           (ptr >> 32) != 0x70000000ULL &&
           ptr != 0x7000000038ULL &&
           ptr != 0x7000000028ULL &&
           ptr != 0x7000000018ULL;
}

// --- Backend memori: 0=process_vm (default), 1=proc_mem ala Zytron Driver 6 ---
// Driver 6 Zytron (cheat_read_mem/write_mem @0x15a498/0x159b80): fd /proc/<pid>/mem
// dibuka O_RDWR sekali (lazy), lalu pread/pwrite per operasi. Di sini fd di-cache
// dan dibuka ulang cuma kalau pid berubah; pread/pwrite aman dipakai bareng thread.
static std::atomic<int> g_mem_backend{0};
static std::mutex g_memfd_mutex;
static int g_mem_fd = -1;
static int g_mem_fd_pid = 0;

int ensure_mem_fd(int pid) {
    std::lock_guard<std::mutex> lock(g_memfd_mutex);
    if (g_mem_fd >= 0 && g_mem_fd_pid == pid) return g_mem_fd;
    if (g_mem_fd >= 0) { close(g_mem_fd); g_mem_fd = -1; g_mem_fd_pid = 0; }
    char path[64];
    std::snprintf(path, sizeof(path), "/proc/%d/mem", pid);
    int fd = open(path, O_RDWR);
    if (fd < 0) return -1;
    g_mem_fd = fd;
    g_mem_fd_pid = pid;
    return fd;
}

bool read_bytes(int pid, uintptr_t remote_addr, void* local_buf, size_t size) {
    if (pid <= 0 || size == 0 || !is_valid_ptr(remote_addr) || local_buf == nullptr) return false;
    if (size > std::numeric_limits<uintptr_t>::max() - remote_addr) return false;
    if (g_mem_backend.load(std::memory_order_relaxed) == 1) {
        int fd = ensure_mem_fd(pid);
        if (fd < 0) return false;
        size_t done = 0;
        while (done < size) {
            ssize_t n = pread(fd, static_cast<uint8_t*>(local_buf) + done, size - done,
                              static_cast<off_t>(remote_addr + done));
            if (n < 0) { if (errno == EINTR) continue; return false; }
            if (n <= 0) return false;
            done += static_cast<size_t>(n);
        }
        return true;
    }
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

template <typename T> bool try_read(int pid, uintptr_t address, T& out_val) { return read_bytes(pid, address, &out_val, sizeof(T)); }
uintptr_t read_pointer(int pid, uintptr_t address) { uintptr_t p=0; try_read(pid, address, p); return p; }

bool process_matches_package(int pid, const std::string& package_name) {
    if (pid <= 0) return false;
    std::ifstream f("/proc/" + std::to_string(pid) + "/cmdline", std::ios::binary);
    if (!f.is_open()) return false;
    std::string cmd; std::getline(f, cmd, '\0'); return cmd == package_name;
}

int get_pid_by_package(const std::string& package_name) {
    DIR* dir = opendir("/proc"); if (!dir) return -1;
    int found = -1; struct dirent* e;
    while ((e = readdir(dir)) != nullptr) {
        if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
        int pid = std::atoi(e->d_name);
        if (process_matches_package(pid, package_name)) { found = pid; break; }
    }
    closedir(dir); return found;
}

// Base = baris terakhir libil2cpp.so dengan r--p offset 0 (perilaku versi yang terbukti jalan).
uintptr_t get_module_base(int pid, const std::string& module_name) {
    std::ifstream maps("/proc/" + std::to_string(pid) + "/maps");
    if (!maps.is_open()) return 0;
    std::string line; uintptr_t base_addr = 0;
    while (std::getline(maps, line)) {
        if (line.find(module_name) == std::string::npos) continue;
        if (line.find("r--p 00000000") == std::string::npos) continue;
        size_t dash = line.find('-');
        if (dash == std::string::npos) continue;
        base_addr = std::strtoull(line.substr(0, dash).c_str(), nullptr, 16);
    }
    return base_addr;
}

std::string get_object_class_name(int pid, uintptr_t obj_ptr) {
    if (!is_valid_ptr(obj_ptr)) return "";
    uintptr_t klass = read_pointer(pid, obj_ptr);
    if (!is_valid_ptr(klass)) return "";
    uintptr_t name_ptr = read_pointer(pid, klass + 0x10);
    if (!is_valid_ptr(name_ptr)) return "";
    char buf[64]{}; if (!read_bytes(pid, name_ptr, buf, 63)) return "";
    return std::string(buf);
}

std::string read_il2cpp_string(int pid, uintptr_t str_ptr) {
    if (!is_valid_ptr(str_ptr)) return "";
    int32_t len = 0; if (!try_read(pid, str_ptr + 0x10, len) || len <= 0 || len > 128) return "";
    std::vector<uint16_t> buf(len, 0);
    if (!read_bytes(pid, str_ptr + 0x14, buf.data(), len * 2)) return "";
    std::string out; for (int i = 0; i < len; i++) { if (buf[i] >= 32 && buf[i] < 127) out.push_back((char)buf[i]); }
    return out;
}

bool try_get_player_pos(int pid, uintptr_t ent_ptr, Vector3& out) {
    uintptr_t tr_m = read_pointer(pid, ent_ptr + 0x58); if (!is_valid_ptr(tr_m)) return false;
    uintptr_t tr_n = read_pointer(pid, tr_m + 0x10); if (!is_valid_ptr(tr_n)) return false;
    uintptr_t mat_p = read_pointer(pid, tr_n + 0x38); if (!is_valid_ptr(mat_p)) return false;
    if (!try_read(pid, mat_p + 0x90, out)) return false;
    return !(out.x == 0.0f && out.y == 0.0f && out.z == 0.0f) && std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
}

bool try_get_player_hp(int pid, uintptr_t ent_ptr, uint16_t& out_hp) {
    uintptr_t pool = read_pointer(pid, ent_ptr + 0x70); if (!is_valid_ptr(pool)) return false;
    uintptr_t data = read_pointer(pid, pool + 0x10); if (!is_valid_ptr(data)) return false;
    uintptr_t rep0 = read_pointer(pid, data + 0x20); if (!is_valid_ptr(rep0)) return false;
    return try_read(pid, rep0 + 0x18, out_hp);
}

bool write_bytes(int pid, uintptr_t remote_addr, const void* local_buf, size_t size) {
    if (pid <= 0 || size == 0 || !is_valid_ptr(remote_addr) || local_buf == nullptr) return false;
    if (g_mem_backend.load(std::memory_order_relaxed) == 1) {
        int fd = ensure_mem_fd(pid);
        if (fd < 0) return false;
        size_t done = 0;
        while (done < size) {
            ssize_t n = pwrite(fd, static_cast<const uint8_t*>(local_buf) + done, size - done,
                               static_cast<off_t>(remote_addr + done));
            if (n < 0) { if (errno == EINTR) continue; return false; }
            if (n <= 0) return false;
            done += static_cast<size_t>(n);
        }
        return true;
    }
    struct iovec local_iov { const_cast<void*>(local_buf), size };
    struct iovec remote_iov { reinterpret_cast<void*>(remote_addr), size };
    ssize_t nwrite = process_vm_writev(pid, &local_iov, 1, &remote_iov, 1, 0);
    return nwrite == static_cast<ssize_t>(size);
}

struct Quaternion { float x, y, z, w; };

Quaternion CalcLookRotation(Vector3 from, Vector3 to) {
    Vector3 forward = { to.x - from.x, to.y - from.y, to.z - from.z };
    float len = std::sqrt(forward.x*forward.x + forward.y*forward.y + forward.z*forward.z);
    if (len > 0.0001f) {
        forward.x /= len; forward.y /= len; forward.z /= len;
    }

    Vector3 up = { 0.0f, 1.0f, 0.0f };
    Vector3 right = {
        up.y * forward.z - up.z * forward.y,
        up.z * forward.x - up.x * forward.z,
        up.x * forward.y - up.y * forward.x
    };
    float rlen = std::sqrt(right.x*right.x + right.y*right.y + right.z*right.z);
    if (rlen > 0.0001f) {
        right.x /= rlen; right.y /= rlen; right.z /= rlen;
    }

    up = {
        forward.y * right.z - forward.z * right.y,
        forward.z * right.x - forward.x * right.z,
        forward.x * right.y - forward.y * right.x
    };

    float m00 = right.x, m01 = up.x, m02 = forward.x;
    float m10 = right.y, m11 = up.y, m12 = forward.y;
    float m20 = right.z, m21 = up.z, m22 = forward.z;

    Quaternion q;
    float trace = m00 + m11 + m22;
    if (trace > 0) {
        float s = 0.5f / std::sqrt(trace + 1.0f);
        q.w = 0.25f / s;
        q.x = (m21 - m12) * s;
        q.y = (m02 - m20) * s;
        q.z = (m10 - m01) * s;
    } else {
        if (m00 > m11 && m00 > m22) {
            float s = 2.0f * std::sqrt(1.0f + m00 - m11 - m22);
            q.w = (m21 - m12) / s;
            q.x = 0.25f * s;
            q.y = (m01 + m10) / s;
            q.z = (m02 + m20) / s;
        } else if (m11 > m22) {
            float s = 2.0f * std::sqrt(1.0f + m11 - m00 - m22);
            q.w = (m02 - m20) / s;
            q.x = (m01 + m10) / s;
            q.y = 0.25f * s;
            q.z = (m12 + m21) / s;
        } else {
            float s = 2.0f * std::sqrt(1.0f + m22 - m00 - m11);
            q.w = (m10 - m01) / s;
            q.x = (m02 + m20) / s;
            q.y = (m12 + m21) / s;
            q.z = 0.25f * s;
        }
    }
    return q;
}

bool get_zytron_bone_pos(int pid, uintptr_t player_ptr, uintptr_t offset, Vector3& out_pos) {
    // Jalur daemon (get_bone_world_position di libsocket_decrypted.so), BUKAN baca Vec3 langsung:
    //   bonePtr      = *(player + offset)          (managed bone object)
    //   nativeTr     = *(bonePtr + 0x10)           (m_CachedPtr -> native Transform)
    //   hierarchy    = *(nativeTr + 0x38)
    //   transforms   = *(hierarchy + 0x18)         (array TRS, stride 0x30)
    //   parentIdx    = *(hierarchy + 0x20)         (int32 array)
    //   idx          = *(int32*)(nativeTr + 0x40)  (indeks node tulang ini)
    //   worldPos     = komposisi hierarchy: pos awal dari TRS node, lalu tiap parent
    //                  pos = rotasiQuat(parent) * pos + translasiParent, maks 49 level.
    // TRS 0x30: floats [0..2]=translasi, [4..7]=quaternion (x,y,z,w), sisanya scale/padding.
    if (!is_valid_ptr(player_ptr) || offset == 0) return false;

    uintptr_t bone_ptr = read_pointer(pid, player_ptr + offset);
    if (!is_valid_ptr(bone_ptr)) return false;
    uintptr_t native_tr = read_pointer(pid, bone_ptr + 0x10);
    if (!is_valid_ptr(native_tr)) return false;
    // Level ekstra (call-site daemon): nodeA = *(native+0x10); hierarchy/idx dibaca dari nodeA.
    uintptr_t nodeA = read_pointer(pid, native_tr + 0x10);
    if (!is_valid_ptr(nodeA)) return false;
    native_tr = nodeA;
    uintptr_t hierarchy = read_pointer(pid, native_tr + 0x38);
    if (!is_valid_ptr(hierarchy)) return false;
    uintptr_t transforms = read_pointer(pid, hierarchy + 0x18);
    uintptr_t indices = read_pointer(pid, hierarchy + 0x20);
    if (!is_valid_ptr(transforms) || !is_valid_ptr(indices)) return false;

    int32_t idx = 0;
    if (!try_read(pid, native_tr + 0x40, idx)) return false;

    float first[12] = {0};
    if (!read_bytes(pid, transforms + (uintptr_t)(uint32_t)idx * 0x30, first, 12 * sizeof(float))) return false;
    Vector3 pos{first[0], first[1], first[2]};

    auto read_parent_idx = [&](int32_t i, int32_t& out) -> bool {
        return try_read(pid, indices + (uintptr_t)(uint32_t)i * 4, out);
    };
    int32_t parent = -1;
    if (!read_parent_idx(idx, parent)) return false;

    for (int depth = 0; depth < 49 && parent >= 0; depth++) {
        float trs[12] = {0};
        if (!read_bytes(pid, transforms + (uintptr_t)(uint32_t)parent * 0x30, trs, 12 * sizeof(float))) return false;
        float qx = trs[4], qy = trs[5], qz = trs[6], qw = trs[7];
        // Scale parent WAJIB diterapkan sebelum rotasi (node root rig scale ~1.5033;
        // tanpa ini seluruh skeleton menyusut ke arah root -> stickman mini).
        float x = pos.x * trs[8], y = pos.y * trs[9], z = pos.z * trs[10];
        float m00 = 1.0f - 2.0f * (qy * qy + qz * qz);
        float m01 = 2.0f * (qx * qy - qz * qw);
        float m02 = 2.0f * (qx * qz + qy * qw);
        float m10 = 2.0f * (qx * qy + qz * qw);
        float m11 = 1.0f - 2.0f * (qx * qx + qz * qz);
        float m12 = 2.0f * (qy * qz - qx * qw);
        float m20 = 2.0f * (qx * qz - qy * qw);
        float m21 = 2.0f * (qy * qz + qx * qw);
        float m22 = 1.0f - 2.0f * (qx * qx + qy * qy);
        pos.x = m00 * x + m01 * y + m02 * z + trs[0];
        pos.y = m10 * x + m11 * y + m12 * z + trs[1];
        pos.z = m20 * x + m21 * y + m22 * z + trs[2];
        if (!read_parent_idx(parent, parent)) return false;
    }

    if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z)) return false;
    if (pos.x == 0.0f && pos.y == 0.0f && pos.z == 0.0f) return false;
    out_pos = pos;
    return true;
}

Vector3 get_aim_target(int pid, uintptr_t ent, int mode, const Vector3& fallback_base) {
    Vector3 head{0,0,0}, body{0,0,0}, root{0,0,0};
    bool has_head = get_zytron_bone_pos(pid, ent, 0x728, head);
    bool has_body = get_zytron_bone_pos(pid, ent, 0x730, body);
    bool has_root = get_zytron_bone_pos(pid, ent, 0x750, root);

    if (mode == 0) { // Mode 0 (Unsafe Headshot)
        if (has_head) return head;
        Vector3 fb = fallback_base; fb.y += 1.7f; return fb;
    } else if (mode == 2) { // Mode 2 (Safe Bodyshot)
        if (has_root) return root;
        if (has_body) return body;
        Vector3 fb = fallback_base; fb.y += 1.0f; return fb;
    } else { // Mode 1 (Safe Body+Head): target = head + (body - head) * 0.35f
        if (has_head && has_body) {
            Vector3 target;
            target.x = head.x + (body.x - head.x) * 0.35f;
            target.y = head.y + (body.y - head.y) * 0.35f;
            target.z = head.z + (body.z - head.z) * 0.35f;
            return target;
        }
        if (has_head) return head;
        if (has_body) return body;
        Vector3 fb = fallback_base; fb.y += 1.4f; return fb;
    }
}

bool read_aimsilent_enabled() {
    std::ifstream f("/data/local/tmp/hihu_aimsilent.txt");
    if (!f.is_open()) return true;  // file belum ada: perilaku lama (selalu aktif)
    std::string s;
    if (!std::getline(f, s) || s.empty()) return true;
    return s[0] != '0';
}

int read_aim_mode() {
    std::ifstream f("/data/local/tmp/hihu_aim_mode.txt");
    if (!f.is_open()) return 1; // Default mode 1 (Safe Body+Head)
    std::string mode_str;
    if (std::getline(f, mode_str)) {
        if (!mode_str.empty()) {
            if (mode_str[0] == '0') return 0;
            if (mode_str[0] == '2') return 2;
        }
    }
    return 1;
}

// --- FOV + head% config (file, biar bisa dituning dari adb shell tanpa rebuild) ---
// Zytron: DAT_002ccd70 = radius FOV (pixel, dibandingkan ke jarak layar ke crosshair),
//         DAT_002ccd78 = headshot % untuk roll rand() di aim_silent_thread.
float read_fov_radius() {
    std::ifstream f("/data/local/tmp/hihu_fov.txt");
    if (!f.is_open()) return 300.0f; // default 300px di basis 1920x1080
    float v = 300.0f;
    if (!(f >> v) || !std::isfinite(v)) return 300.0f;
    if (v < 0.0f) v = 0.0f;          // 0 = FOV off (nggak ada target yg lolos, sama kayak Zytron)
    if (v > 2000.0f) v = 2000.0f;
    return v;
}

int read_head_pct() {
    std::ifstream f("/data/local/tmp/hihu_headpct.txt");
    if (!f.is_open()) return 50;
    int v = 50;
    if (!(f >> v)) return 50;
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    return v;
}

// Instrumentasi Fase 0: flag debug statistik tick (hihu_debug.txt isi "1"), default off.
bool read_debug_enabled() {
    std::ifstream f("/data/local/tmp/hihu_debug.txt");
    if (!f.is_open()) return false;
    std::string s;
    if (!std::getline(f, s) || s.empty()) return false;
    return s[0] == '1';
}

// Backend dari file /data/local/tmp/hihu_backend.txt: "proc_mem" -> Driver 6 Zytron
// (/proc/pid/mem pread/pwrite), selain itu process_vm (default, perilaku lama).
// Guard lab: proc_mem HANYA aktif buat package game sendiri (ANTI-CHEAT LAB),
// package lain ditolak dan fallback ke process_vm.
int read_mem_backend(const std::string& pkg) {
    std::ifstream f("/data/local/tmp/hihu_backend.txt");
    std::string mode = "process_vm";
    if (f.is_open()) { if (!(f >> mode)) mode = "process_vm"; }
    if (mode == "proc_mem") {
        if (pkg != "com.dts.freefiremax") {
            std::printf("[BACKEND] proc_mem ditolak utk package non-lab '%s', fallback process_vm\n", pkg.c_str());
            std::fflush(stdout);
            return 0;
        }
        std::printf("[BACKEND] proc_mem (ala Zytron Driver 6) aktif utk package lab '%s'\n", pkg.c_str());
        std::fflush(stdout);
        return 1;
    }
    std::printf("[BACKEND] process_vm aktif\n");
    std::fflush(stdout);
    return 0;
}

static long long monotonic_ns() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

// --- Shared state scanner (main loop) -> aim thread (niru DAT_00358e00/e08 + DAT_00359220 Zytron) ---
static std::atomic<int> g_aim_pid{0};
static std::atomic<uintptr_t> g_aim_local{0};
static std::atomic<uintptr_t> g_aim_target{0};
static std::atomic<bool> g_aim_target_active{false};
static std::atomic<long long> g_aim_tick_ns{0}; // monotonic_ns publish sukses terakhir scanner (freshness gate aim thread)

// aim_silent_thread (libsocket_decrypted.so @0x15a670): busy-loop sched_yield, BUKAN nebeng loop 30 FPS.
// Aktif hanya kalau silent enabled + target aktif; target mati (byte +0x7c) -> sleep 1ms; nggak aktif -> 50ms.
// Roll head/body tiap ganti target / >201ms: rand()%100 < headPct (mode 0/2 = paksa kepala/badan).
// gunPos dari aimObj+0x4c, kalau nol fallback +0x40. delta raw (bonePos - gunPos) -> +0x40 SAJA
// (+0xd0 tidak punya field di JNHPMNJDKEN OB56 maupun CGKJLKPMGDJ OB55; objek berakhir ~0xA0).
[[noreturn]] static void aim_silent_thread_fn() {
    bool seeded = false;
    bool enabled = false;
    int aim_mode = 1;
    int head_pct = 50;
    long long last_cfg_ns = 0;
    uintptr_t last_target = 0;
    long long last_roll_ns = 0;
    bool roll_head = true;
    // STEP-CRASH-2: cache validasi klass aim_obj (pointer + hasil + waktu cek terakhir)
    uintptr_t aim_chk_ptr = 0;
    bool aim_chk_ok = false;
    long long aim_chk_ns = 0;

    while (true) {
        long long now_ns = monotonic_ns();
        if (now_ns - last_cfg_ns > 50000000LL) { // baca file config maks ~20x/detik, jangan tiap spin
            enabled = read_aimsilent_enabled();
            aim_mode = read_aim_mode();
            head_pct = read_head_pct();
            last_cfg_ns = now_ns;
        }

        int pid = g_aim_pid.load(std::memory_order_relaxed);
        uintptr_t local_ent = g_aim_local.load(std::memory_order_relaxed);
        uintptr_t target = g_aim_target.load(std::memory_order_relaxed);
        // Freshness: publish scanner terakhir harus <200ms; lebih tua = match berakhir -> jangan nulis.
        if (!enabled || pid <= 0 || !is_valid_ptr(local_ent) || !is_valid_ptr(target) ||
            !g_aim_target_active.load(std::memory_order_relaxed) ||
            now_ns - g_aim_tick_ns.load(std::memory_order_relaxed) > 200000000LL) {
            usleep(50000); // 50ms, sama kayak cabang inactive Zytron
            continue;
        }

        uint8_t dead = 0;
        if (!try_read(pid, target + 0x7c, dead) || dead != 0) {
            usleep(1000); // 1ms, sama kayak cabang target mati Zytron
            continue;
        }

        // STEP-CRASH-2: lokal mati/respawn -> aim_obj tidak valid, jangan menulis apa pun.
        uint8_t local_dead = 0;
        if (try_read(pid, local_ent + 0x7c, local_dead) && local_dead != 0) {
            usleep(1000);
            continue;
        }

        if (target != last_target || now_ns - last_roll_ns > 200999999LL) {
            if (!seeded) { srand((unsigned)time(nullptr)); seeded = true; }
            last_target = target;
            last_roll_ns = now_ns;
            if (aim_mode == 0)      roll_head = true;
            else if (aim_mode == 2) roll_head = false;
            else                    roll_head = (rand() % 100 < head_pct);
        }

        Vector3 bone_pos{};
        bool has_bone = false;
        float h_off = 0.0f;
        if (roll_head) { has_bone = get_zytron_bone_pos(pid, target, 0x728, bone_pos); h_off = 0.04f; }
        else           { has_bone = get_zytron_bone_pos(pid, target, 0x738, bone_pos); h_off = -0.08f; }
        if (!has_bone) { sched_yield(); continue; }

        uintptr_t aim_obj = read_pointer(pid, local_ent + 0xf28);
        if (!is_valid_ptr(aim_obj)) aim_obj = read_pointer(pid, local_ent + 0xf20);
        if (!is_valid_ptr(aim_obj)) { sched_yield(); continue; }

        // STEP-CRASH-2: aim_obj wajib klass JNHPMNJDKEN (slot basi/ke-reuse ditolak).
        // Dicek ulang tiap ganti pointer atau tiap 100ms — cukup murah, menutup jendela
        // tulis ke objek hasil reuse heap selama transisi scene/respawn.
        if (aim_obj != aim_chk_ptr || now_ns - aim_chk_ns > 100000000LL) {
            aim_chk_ptr = aim_obj;
            aim_chk_ns = now_ns;
            aim_chk_ok = (get_object_class_name(pid, aim_obj) == "JNHPMNJDKEN");
        }
        if (!aim_chk_ok) { sched_yield(); continue; }

        Vector3 gun_pos{0, 0, 0};
        if (!try_read(pid, aim_obj + 0x4c, gun_pos)) { sched_yield(); continue; }
        if (gun_pos.x == 0.0f && gun_pos.y == 0.0f && gun_pos.z == 0.0f) {
            // Fallback Zytron: +0x4c nol -> baca arah di +0x40 sebagai sumber vec
            if (!try_read(pid, aim_obj + 0x40, gun_pos)) { sched_yield(); continue; }
        }
        if (!std::isfinite(gun_pos.x) || !std::isfinite(gun_pos.y) || !std::isfinite(gun_pos.z) ||
            (gun_pos.x == 0.0f && gun_pos.y == 0.0f && gun_pos.z == 0.0f)) {
            sched_yield();
            continue;
        }

        Vector3 delta{bone_pos.x - gun_pos.x, bone_pos.y + h_off - gun_pos.y, bone_pos.z - gun_pos.z};
        if (!std::isfinite(delta.x) || !std::isfinite(delta.y) || !std::isfinite(delta.z)) {
            sched_yield();
            continue;
        }
        // HANYA +0x40 (Vector3 DMHAABEHJFF yang sah). Tulisan +0xd0 lama = inter-object
        // corruption (di luar alokasi) -> crash cluster a1f9ee8 _13.._18 (STEP-CRASH-3).
        write_bytes(pid, aim_obj + 0x40, &delta, sizeof(Vector3));
        sched_yield();
    }
}

// Batch 6: identitas class Unity lewat Il2Cpp klass -> name pointer.
static bool has_keyword(const std::string& cn, const char* kw) {
    return cn.find(kw) != std::string::npos;
}

static bool bone_keyword_class(const std::string& cn) {
    return has_keyword(cn, "Animator") || has_keyword(cn, "Animation") ||
           has_keyword(cn, "Avatar")  || has_keyword(cn, "Renderer") ||
           has_keyword(cn, "Bone")     || has_keyword(cn, "Skeleton") ||
           has_keyword(cn, "Rig")      || has_keyword(cn, "Mesh") ||
           has_keyword(cn, "Transform");
}

// Il2Cpp object: klass @0x0, m_CachedPtr (native) @0x10.
static bool looks_like_transform_ptr(int pid, uintptr_t p) {
    if (!is_valid_ptr(p)) return false;
    uintptr_t native = read_pointer(pid, p + 0x10);
    return is_valid_ptr(native);
}

// Elemen array tulang wajah benar-benar bertipe Transform, bukan sekadar pointer valid.
static bool is_transform_element(int pid, uintptr_t el) {
    if (!looks_like_transform_ptr(pid, el)) return false;
    std::string cn = get_object_class_name(pid, el);
    return cn == "Transform" || has_keyword(cn, "Transform");
}

// Batch 6: pemindai satu region objek.
// A) Il2CppArray<Transform>: length @arr+0x10, elemen @arr+0x18 (wajah >=3 elemen Transform)
// B) Blok pointer native: hanya dicetak kalau class-nya memang berkaitan tulang/renderer.
static int scan_bone_region(int pid, uintptr_t base, const char* tag, uint64_t lo, uint64_t hi) {
    if (!is_valid_ptr(base)) return 0;
    int found = 0;

    for (uint64_t off = lo; off <= hi; off += 8) {
        uintptr_t arr = read_pointer(pid, base + off);
        if (!is_valid_ptr(arr)) continue;

        // A) Il2CppArray<Transform>: header length di +0x10, data mulai +0x18
        int32_t len = 0;
        if (try_read(pid, arr + 0x10, len) && len >= 2 && len <= 128) {
            int tHits = 0, anyHits = 0;
            const int probe = len < 24 ? len : 24;
            for (int i = 0; i < probe; ++i) {
                uintptr_t el = read_pointer(pid, arr + 0x18 + i * 8);
                if (is_transform_element(pid, el)) ++tHits;
                else if (looks_like_transform_ptr(pid, el)) ++anyHits;
            }
            if (tHits >= 3) {
                // std::printf("[BONE_SCAN] %s BONES Array Offset: 0x%lx | Owner: 0x%lx | Array Ptr: 0x%lx | Length: %d | transforms=%d anyPtr=%d\n",
                //             tag, (unsigned long)off, (unsigned long)base, (unsigned long)arr, len, tHits, anyHits);
                // std::fflush(stdout);
                ++found;
                continue;
            }
        }

        // B) Blok pointer native: filter ketat berdasarkan nama class.
        std::string cn = get_object_class_name(pid, arr);
        if (bone_keyword_class(cn)) {
            int hits = 0;
            for (int i = 0; i < 16; ++i) {
                uintptr_t el = read_pointer(pid, arr + i * 8);
                if (looks_like_transform_ptr(pid, el)) ++hits;
            }
            if (hits >= 6) {
                // std::printf("[BONE_SCAN] %s Native Offset: 0x%lx | Owner: 0x%lx | Ptr: 0x%lx | hits=%d [%s]\n",
                //             tag, (unsigned long)off, (unsigned long)base, (unsigned long)arr, hits, cn.c_str());
                // std::fflush(stdout);
                ++found;
            }
        }
    }
    return found;
}

// Batch 6: scanner array tulang. Root: ENT Player + TR m_CachedTransform.
// Komponen berkualitas (Animator/Avatar/Renderer/Mesh/dst) didahulukan, dipindai,
// lalu pointer keyword di dalamnya diikuti satu level lagi (NST).
struct BoneObj { uintptr_t ptr; uint64_t off; std::string cls; int score; };

int ScanBones(int pid, uintptr_t ent_ptr) {
    int found = 0;

    uintptr_t roots[2]; int nRoots = 0;
    roots[nRoots++] = ent_ptr;
    uintptr_t transform_root = read_pointer(pid, ent_ptr + 0x58); // m_CachedTransform
    if (is_valid_ptr(transform_root)) roots[nRoots++] = transform_root;

    for (int b = 0; b < nRoots; ++b) {
        found += scan_bone_region(pid, roots[b], (b == 0) ? "ENT" : "TR", 0x100, 0x800);
    }

    // Kumpulkan objek komponen dari field entitas, beri skor keyword, utamakan yang relevan.
    std::vector<BoneObj> comps;
    for (uint64_t off = 0x100; off <= 0x800; off += 8) {
        uintptr_t obj = read_pointer(pid, ent_ptr + off);
        if (!is_valid_ptr(obj)) continue;
        uintptr_t klass = read_pointer(pid, obj);
        uintptr_t native = read_pointer(pid, obj + 0x10);
        if (!is_valid_ptr(klass) || !is_valid_ptr(native)) continue;
        std::string cls = get_object_class_name(pid, obj);
        int score = 0;
        if (bone_keyword_class(cls)) score = 1;
        if (has_keyword(cls, "Animator"))  score += 3;
        if (has_keyword(cls, "Avatar"))   score += 3;
        if (has_keyword(cls, "Renderer"))  score += 2;
        if (has_keyword(cls, "Mesh"))      score += 1;
        comps.push_back(BoneObj{obj, off, cls, score});
    }
    std::stable_sort(comps.begin(), comps.end(),
                     [](const BoneObj& a, const BoneObj& b) { return a.score > b.score; });

    int compScanned = 0, nestedScanned = 0;
    for (size_t i = 0; i < comps.size() && compScanned < 10; ++i) {
        const BoneObj& c = comps[i];
        // std::printf("[BONE_SCAN] CMP LIST ent+0x%lx cls=%s score=%d\n",
        //             (unsigned long)c.off, c.cls.empty() ? "?" : c.cls.c_str(), c.score);
        // std::fflush(stdout);

        found += scan_bone_region(pid, c.ptr, "CMP", 0x00, 0x400);
        ++compScanned;

        // Depth 1: ikuti objek keyword di dalam komponen lalu pindai region-nya.
        for (uint64_t f = 0x00; f <= 0x400; f += 8) {
            if (nestedScanned >= 8) break;
            uintptr_t sub = read_pointer(pid, c.ptr + f);
            if (!is_valid_ptr(sub)) continue;
            uintptr_t subKlass = read_pointer(pid, sub);
            uintptr_t subNative = read_pointer(pid, sub + 0x10);
            if (!is_valid_ptr(subKlass) || !is_valid_ptr(subNative)) continue;
            std::string subCls = get_object_class_name(pid, sub);
            if (!bone_keyword_class(subCls)) continue;
            found += scan_bone_region(pid, sub, "NST", 0x00, 0x300);
            ++nestedScanned;
        }
    }

    // std::printf("[BONE_SCAN] round done: roots=%d comps=%d nested=%d candidates=%d ent=0x%lx\n",
    //             nRoots, compScanned, nestedScanned, found, (unsigned long)ent_ptr);
    // std::fflush(stdout);
    return found;
}

// WorldToScreen: kolom-maju (column-major) sesuai layout matriks Unity.
bool WorldToScreen(const Vector3& pos, const Matrix4x4& view, const Matrix4x4& proj, float w, float h, Vector2& out) {
    // World -> Camera space
    float cx = pos.x*view.m[0][0] + pos.y*view.m[0][1] + pos.z*view.m[0][2] + view.m[0][3];
    float cy = pos.x*view.m[1][0] + pos.y*view.m[1][1] + pos.z*view.m[1][2] + view.m[1][3];
    float cz = pos.x*view.m[2][0] + pos.y*view.m[2][1] + pos.z*view.m[2][2] + view.m[2][3];
    float cw = pos.x*view.m[3][0] + pos.y*view.m[3][1] + pos.z*view.m[3][2] + view.m[3][3];

    if (cw < 0.1f) return false;

    // Camera -> Clip space
    float clipX = cx*proj.m[0][0] + cy*proj.m[1][0] + cz*proj.m[2][0] + cw*proj.m[3][0];
    float clipY = cx*proj.m[0][1] + cy*proj.m[1][1] + cz*proj.m[2][1] + cw*proj.m[3][1];
    float clipW = cx*proj.m[0][3] + cy*proj.m[1][3] + cz*proj.m[2][3] + cw*proj.m[3][3];

    if (clipW < 0.1f) return false;

    float ndcX = clipX / clipW;
    float ndcY = clipY / clipW;

    out.x = (w / 2.0f) * (ndcX + 1.0f);
    out.y = (h / 2.0f) * (1.0f - ndcY);

    // Buang titik di luar frustum biar koordinat nggak jadi angka jutaan.
    if (ndcX < -1.25f || ndcX > 1.25f || ndcY < -1.25f || ndcY > 1.25f) return false;
    if (std::isnan(out.x) || std::isnan(out.y)) return false;
    return true;
}

struct BoneData {
    int index;
    Vector3 worldPos;
    Vector2 screenPos;
    bool visible;
};

// =====================================================
// KONFIGURASI FINAL — HASIL DARI DISCOVERY SCANNER
// =====================================================
constexpr uintptr_t BONE_ARRAY_OFFSET    = 0x200; // di struktur nested
constexpr uintptr_t BONE_POSITION_OFFSET = 0x90;  // Vector3 worldpos di tiap elemen tulang
constexpr int BONE_COUNT                  = 33;

// Helper: baca posisi dunia (Vector3) dari managed Transform* lewat m_CachedPtr (+0x10)
static bool read_transform_world_pos(int pid, uintptr_t tr_managed, Vector3& out_pos) {
    if (!is_valid_ptr(tr_managed)) return false;

    // Managed UnityEngine.Object -> m_CachedPtr (native Transform*) ada di +0x10
    uintptr_t tr_native = read_pointer(pid, tr_managed + 0x10);
    if (!is_valid_ptr(tr_native)) tr_native = tr_managed;

    uintptr_t mat_p = read_pointer(pid, tr_native + 0x38);
    if (!is_valid_ptr(mat_p)) mat_p = tr_native;

    static const uintptr_t pos_offsets[] = { 0x90, 0x88, 0xA0, 0x70 };
    for (uintptr_t off : pos_offsets) {
        Vector3 pos{};
        if (try_read(pid, mat_p + off, pos) || try_read(pid, tr_native + off, pos)) {
            if (std::isfinite(pos.x) && std::isfinite(pos.y) && std::isfinite(pos.z) &&
                std::fabs(pos.x) < 10000.0f && std::fabs(pos.y) < 10000.0f && std::fabs(pos.z) < 10000.0f &&
                !(pos.x == 0.0f && pos.y == 0.0f && pos.z == 0.0f)) {
                out_pos = pos;
                return true;
            }
        }
    }
    return false;
}

bool try_get_bone_transforms(int pid, uintptr_t ent, const Vector3& e_base,
                             const Matrix4x4& view, const Matrix4x4& proj,
                             std::vector<BoneData>& out_bones) {
    out_bones.clear();
    if (!is_valid_ptr(ent)) return false;

    static int boneDbgTick = 0;
    const bool boneDbg = (boneDbgTick++ % 60 == 0);

    // =========================================================================
    // 1. RANTAI UTAMA: ent + 0x138 (UmaAvatarSimple) -> +0x28 (UMAData)
    // =========================================================================
    uintptr_t avatar_simple = read_pointer(pid, ent + 0x138);
    uintptr_t uma_data = is_valid_ptr(avatar_simple) ? read_pointer(pid, avatar_simple + 0x28) : 0;
    if (!is_valid_ptr(uma_data)) {
        uma_data = read_pointer(pid, ent + 0x28);
    }

    if (is_valid_ptr(uma_data)) {
        // 1A. Cek myRenderer (UMAData + 0x20) -> wajib dereference m_CachedPtr (+0x10)
        //     Catatan: SkinnedMeshRenderer tidak punya field C# m_bones di +0x28;
        //     +0x10 adalah pointer native C++ SkinnedMeshRenderer*.
        uintptr_t my_renderer = read_pointer(pid, uma_data + 0x20);
        if (is_valid_ptr(my_renderer)) {
            uintptr_t native_renderer = read_pointer(pid, my_renderer + 0x10);
            if (boneDbg) {
                // std::printf("[BONE_DBG] uma_data=0x%lx myRenderer=0x%lx nativeRenderer=0x%lx\n",
                //             (unsigned long)uma_data, (unsigned long)my_renderer, (unsigned long)native_renderer);
                // std::fflush(stdout);
            }

            // Probe blok pointer tulang di native SkinnedMeshRenderer jika tersedia
            if (is_valid_ptr(native_renderer)) {
                static const uintptr_t kNativeBoneArrayOffs[] = { 0x100, 0x108, 0x110, 0x118, 0x120, 0x130, 0x140 };
                for (uintptr_t b_off : kNativeBoneArrayOffs) {
                    uintptr_t arr_ptr = read_pointer(pid, native_renderer + b_off);
                    int32_t arr_cnt = 0;
                    try_read(pid, native_renderer + b_off + 0x10, arr_cnt);
                    if (!is_valid_ptr(arr_ptr) || arr_cnt < 8 || arr_cnt > 150) continue;

                    int found = 0;
                    out_bones.clear();
                    for (int i = 0; i < arr_cnt && i < 33; ++i) {
                        uintptr_t tr_cand = read_pointer(pid, arr_ptr + i * 8ULL);
                        Vector3 pos{};
                        if (!read_transform_world_pos(pid, tr_cand, pos)) continue;
                        if (pos.DistanceTo(e_base) > 3.5f) continue; // sanity: tulang harus dekat entitas
                        Vector2 screen{};
                        if (WorldToScreen(pos, view, proj, 1920.0f, 1080.0f, screen)) {
                            out_bones.push_back(BoneData{i, pos, screen, true});
                            found++;
                        }
                    }
                    if (found >= 5) {
                        if (boneDbg) {
                            // std::printf("[BONE_FOUND] %d tulang via nativeRenderer+0x%lx\n", found, (unsigned long)b_off);
                            // std::fflush(stdout);
                        }
                        return true;
                    }
                }
            }
        }

        // 1B. UMAData.animatedBonesTable (dump.cs: Dictionary<String, Transform> @ 0xD8)
        //     Struktur Il2CppDictionary (64-bit): entries @ +0x18, count @ +0x20,
        //     data mulai entries + 0x20, stride Entry = 24 byte (hash@0x0, key@0x8, value@0x10)
        uintptr_t bone_dict = read_pointer(pid, uma_data + 0xD8);
        if (is_valid_ptr(bone_dict)) {
            uintptr_t entries_arr = read_pointer(pid, bone_dict + 0x18);
            int32_t dict_count = 0;
            try_read(pid, bone_dict + 0x20, dict_count);

            if (boneDbg) {
                // std::printf("[UMA_DICT] bone_dict=0x%lx entries=0x%lx count=%d\n",
                //             (unsigned long)bone_dict, (unsigned long)entries_arr, dict_count);
                // std::fflush(stdout);
            }

            if (is_valid_ptr(entries_arr) && dict_count >= 5 && dict_count <= 256) {
                out_bones.clear();
                int found_dict = 0;
                for (int i = 0; i < dict_count && i < 64; ++i) {
                    uintptr_t entry_ptr = entries_arr + 0x20 + static_cast<uintptr_t>(i) * 24ULL;
                    int32_t hash = -1;
                    if (!try_read(pid, entry_ptr, hash) || hash < 0) continue;

                    uintptr_t bone_tr = read_pointer(pid, entry_ptr + 0x10); // Entry.value (Transform*)
                    Vector3 b_pos{};
                    if (!read_transform_world_pos(pid, bone_tr, b_pos)) continue;

                    Vector2 screen{};
                    if (WorldToScreen(b_pos, view, proj, 1920.0f, 1080.0f, screen)) {
                        out_bones.push_back(BoneData{i, b_pos, screen, true});
                        found_dict++;
                    }
                }
                if (found_dict >= 3) {
                    if (boneDbg) {
                        // std::printf("[BONE_FOUND] %d tulang via UMAData.animatedBonesTable\n", found_dict);
                        // std::fflush(stdout);
                    }
                    return true;
                }
            }
        }
    }

    // =========================================================================
    // 2. FALLBACK A: Transform root (ent + 0x58) -> m_CachedPtr (+0x10) -> m_Children
    // =========================================================================
    uintptr_t root_tr_managed = read_pointer(pid, ent + 0x58);
    uintptr_t root_tr_native = is_valid_ptr(root_tr_managed) ? read_pointer(pid, root_tr_managed + 0x10) : 0;
    if (is_valid_ptr(root_tr_native)) {
        // Di native Unity Transform (ARM64), m_Children dynamic_array<Transform*>
        // menyimpan data pointer dan size (capacity/size berdekatan).
        static const uintptr_t kChildVecOffs[] = { 0x60, 0x68, 0x70, 0x78, 0x80, 0x88 };
        for (uintptr_t c_off : kChildVecOffs) {
            uintptr_t items = read_pointer(pid, root_tr_native + c_off);
            int32_t count = 0;
            if (!try_read(pid, root_tr_native + c_off + 0x10, count) || count < 3 || count > 200) {
                try_read(pid, root_tr_native + c_off + 0x08, count);
            }
            if (!is_valid_ptr(items) || count < 3 || count > 200) continue;

            out_bones.clear();
            int found = 0;
            float minY = FLT_MAX, maxY = -FLT_MAX;
            for (int i = 0; i < count && i < 33; ++i) {
                uintptr_t child_tr = read_pointer(pid, items + static_cast<uintptr_t>(i) * 8ULL);
                Vector3 pos{};
                if (!read_transform_world_pos(pid, child_tr, pos)) continue;
                if (pos.DistanceTo(e_base) > 3.5f) continue;

                if (pos.y < minY) minY = pos.y;
                if (pos.y > maxY) maxY = pos.y;

                Vector2 screen{};
                if (WorldToScreen(pos, view, proj, 1920.0f, 1080.0f, screen)) {
                    out_bones.push_back(BoneData{i, pos, screen, true});
                    found++;
                }
            }
            if (found >= 3 && (maxY - minY) > 0.35f) {
                if (boneDbg) {
                    // std::printf("[BONE_ALT] %d tulang via native Transform+0x%lx\n", found, (unsigned long)c_off);
                    // std::fflush(stdout);
                }
                return true;
            }
        }
        if (boneDbg) {
            // std::printf("[BONE_ALT] root_tr_native=0x%lx belum menemukan m_Children valid\n", (unsigned long)root_tr_native);
            // std::fflush(stdout);
        }
    }

    // =========================================================================
    // 3. FALLBACK B: Posisi tulang proporsional relatif dari e_base
    //    Memakai 11 indeks tulang terverifikasi dari game:
    //    Spine: 26, 30, 35, 16, 17, 19, 21 | Bahu: 28, 34 | Panggul: 37, 39
    // =========================================================================
    struct RelBone { int idx; float dx; float dy; };
    static const RelBone kRelBones[] = {
        {26,  0.00f, 1.68f}, // Kepala
        {30,  0.00f, 1.48f}, // Leher
        {35,  0.00f, 1.32f}, // Dada Atas
        {28, -0.24f, 1.32f}, // Bahu Kiri
        {34,  0.24f, 1.32f}, // Bahu Kanan
        {16,  0.00f, 1.15f}, // Pusat Dada
        {17,  0.00f, 1.00f}, // Perut
        {19,  0.00f, 0.90f}, // Pinggang
        {21,  0.00f, 0.80f}, // Panggul
        {37, -0.16f, 0.78f}, // Paha Kiri
        {39,  0.16f, 0.78f}  // Paha Kanan
    };
    // Arah kanan kamera (baris ke-0 viewMatrix) agar lebar kiri-kanan selalu sejajar layar
    const float rx = view.m[0][0];
    const float ry = view.m[0][1];
    const float rz = view.m[0][2];

    out_bones.clear();
    for (const auto& rb : kRelBones) {
        Vector3 wpos{
            e_base.x + rx * rb.dx,
            e_base.y + ry * rb.dx + rb.dy,
            e_base.z + rz * rb.dx
        };
        Vector2 screen{};
        if (WorldToScreen(wpos, view, proj, 1920.0f, 1080.0f, screen)) {
            out_bones.push_back(BoneData{rb.idx, wpos, screen, true});
        }
    }
    return !out_bones.empty();
}

struct StaticInfo {
    uintptr_t typeInfo = 0; // *(base + RVA)
    uintptr_t klass    = 0; // kandidat Il2CppClass
    uintptr_t fields   = 0; // pointer static_fields
    int fieldsOff      = -1;
};

bool resolve_game_facade_static(int pid, uintptr_t base, StaticInfo& out) {
    out.typeInfo = read_pointer(pid, base + RVA_GAME_FACADE_TYPEINFO);
    if (!is_valid_ptr(out.typeInfo)) return false;

    // RVA typeinfo kadang menunjuk langsung ke Il2CppClass, kadang ke pointer-nya dulu.
    uintptr_t k1 = read_pointer(pid, out.typeInfo);
    out.klass = is_valid_ptr(k1) ? k1 : out.typeInfo;
    if (!is_valid_ptr(out.klass)) return false;

    // Offset static_fields di Il2CppClass bisa bergeser antar versi Unity/IL2CPP.
    // Coba offset bawaan dulu, lalu scan kandidat, validasi lewat CurrentMatchGame di +0x8.
    static const int kCandidates[] = {
            0xB8, 0x88, 0x90, 0x98, 0xA0, 0xA8, 0xB0,
            0xC0, 0xC8, 0xD0, 0xD8, 0xE0, 0xE8, 0xF0, 0xF8, 0x100, 0x108
    };
    for (int off : kCandidates) {
        uintptr_t cand = read_pointer(pid, out.klass + off);
        if (!is_valid_ptr(cand)) continue;
        out.fields = cand; out.fieldsOff = off;
        uintptr_t mg = read_pointer(pid, cand + 0x8); // GameFacade.CurrentMatchGame
        if (is_valid_ptr(mg)) return true;           // terverifikasi
    }
    // Di lobby match_game bisa null; selama fields-nya valid, terima agar turun ke NO_MATCH, bukan NO_STATIC.
    return is_valid_ptr(out.fields);
}

void emit_waiting(const std::string& reason = "WAITING") {
    // Format tetap 6 field: fields[0]=WAITING, fields[1]=alasan stage
    std::printf("WAITING|%s|0|0.00|0.00|0.00\n", reason.c_str());
    std::fflush(stdout);
}
std::string sanitize(const std::string& v) { std::string r; for (char c : v) { if (c == '|' || c == '\n' || c == '\r') r += '_'; else if (c >= 32 && c != 127) r += c; } return r; }

static bool BlockFinite(const Matrix4x4& m) {
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            if (!std::isfinite(m.m[r][c])) return false;
    return true;
}

// Validasi blok rotasi ortonormal (dipakai untuk rawA = cameraToWorld).
static bool IsRotationLike(const Matrix4x4& m) {
    auto rowNorm = [](const float* r) { return std::sqrt(r[0]*r[0] + r[1]*r[1] + r[2]*r[2]); };
    float n0 = rowNorm(m.m[0]), n1 = rowNorm(m.m[1]), n2 = rowNorm(m.m[2]);
    if (!(n0 > 0.9f && n0 < 1.1f && n1 > 0.9f && n1 < 1.1f && n2 > 0.9f && n2 < 1.1f)) return false;
    float d01 = m.m[0][0]*m.m[1][0] + m.m[0][1]*m.m[1][1] + m.m[0][2]*m.m[1][2];
    float d02 = m.m[0][0]*m.m[2][0] + m.m[0][1]*m.m[2][1] + m.m[0][2]*m.m[2][2];
    float d12 = m.m[1][0]*m.m[2][0] + m.m[1][1]*m.m[2][1] + m.m[1][2]*m.m[2][2];
    return std::fabs(d01) < 0.05f && std::fabs(d02) < 0.05f && std::fabs(d12) < 0.05f;
}

static Matrix4x4 TransposeM(const Matrix4x4& a) {
    Matrix4x4 b{};
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            b.m[r][c] = a.m[c][r];
    return b;
}

int main(int argc, char** argv) {
    std::signal(SIGPIPE, SIG_IGN);
    const char* env_pkg = getenv("HIHU_PKG");
    const std::string pkg = (argc > 1 && argv[1][0] != '\0') ? argv[1] : (env_pkg != nullptr && env_pkg[0] != '\0' ? env_pkg : "com.dts.freefiremax");
    g_mem_backend.store(read_mem_backend(pkg), std::memory_order_relaxed);
    std::thread(aim_silent_thread_fn).detach(); // niruin thread spawn Zytron (FUN_0012110c -> LAB_0015a66c)
    const float yOffset = (argc > 3) ? static_cast<float>(std::atof(argv[3])) : 1.1f; // meter Y ke titik badan
    int pid = -1; uintptr_t base = 0, gf_static = 0;
    std::vector<uint8_t> raw_entries; std::vector<uintptr_t> player_ptrs;

    // Anti-kedip: cache entitas/posisi/warna lokal terakhir + streak kegagalan transient.
    // C++ tidak memakai GC/free; vector di bawah dipakai ulang, bukan alokasi per-frame.
    static int failStreak = 0;
    static uintptr_t last_local_ent = 0;
    static Vector3 last_local_pos{0,0,0};
    static std::string last_local_color;

    while (true) {
        // Gagal sebentar (1 tick) tidak langsung mengirim WAITING; UI mempertahankan frame lama.
        auto silentWait = [&](const char* reason, int us) {
            if (++failStreak >= 12) emit_waiting(reason);
            usleep(us);
        };
        // Tick gagal: matikan gate aim SEKETIKA. Tanpa ini aim thread terus nulis ke objek
        // yang sudah di-free game setelah match berakhir (kandidat koruptor heap -> crash
        // AssetGarbageCol libil2cpp+0xa1f9ee8, tombstone_13/_14 2026-12-17).
        auto clearAimGate = [&]() {
            g_aim_target_active.store(false, std::memory_order_relaxed);
            g_aim_target.store(0, std::memory_order_relaxed);
            g_aim_local.store(0, std::memory_order_relaxed);
        };

        // Instrumentasi Fase 0: statistik tick (hanya dicetak kalau hihu_debug.txt = "1").
        long long tick_start_ns = monotonic_ns();
        static int tickEnemyEmits = 0, tickBoneEmits = 0, tickBytes = 0;
        static std::vector<std::pair<std::string, int>> tickBoneDetail;
        tickEnemyEmits = 0; tickBoneEmits = 0; tickBytes = 0;
        tickBoneDetail.clear();

        if (pid <= 0 || !process_matches_package(pid, pkg)) { pid = get_pid_by_package(pkg); base = 0; gf_static = 0; if (pid <= 0) { clearAimGate(); silentWait("NO_PID", 500000); continue; } }
        if (!is_valid_ptr(base)) { base = get_module_base(pid, "libil2cpp.so"); if (!is_valid_ptr(base)) { clearAimGate(); silentWait("NO_BASE", 500000); continue; } }
        if (!is_valid_ptr(gf_static)) {
            StaticInfo si;
            if (!resolve_game_facade_static(pid, base, si)) {
                static int sDbgTick = 0;
                if (sDbgTick++ % 20 == 0) {
                    // std::printf("[STATIC_DBG] base=0x%lx typeInfo=0x%lx klass=0x%lx fields=0x%lx off=0x%x\n",
                    //             (unsigned long)base, (unsigned long)si.typeInfo,
                    //             (unsigned long)si.klass, (unsigned long)si.fields, si.fieldsOff);
                    // std::fflush(stdout);
                }
                clearAimGate(); silentWait("NO_STATIC", 250000); continue;
            }
            gf_static = si.fields;
        }

        uintptr_t match_game = read_pointer(pid, gf_static + 0x8); if (!is_valid_ptr(match_game)) match_game = read_pointer(pid, gf_static + 0x0);
        if (!is_valid_ptr(match_game)) { gf_static = 0; clearAimGate(); silentWait("NO_MATCH", 250000); continue; }

        uintptr_t dict_ptr = read_pointer(pid, match_game + 0xc8);
        if (!is_valid_ptr(dict_ptr)) { clearAimGate(); silentWait("NO_DICT", 500000); continue; }
        uintptr_t entries = read_pointer(pid, dict_ptr + 0x18); int32_t count = 0;
        if (!is_valid_ptr(entries) || !try_read(pid, dict_ptr + 0x20, count) || count <= 0 || count > 512) { clearAimGate(); silentWait("NO_ENTRIES", 250000); continue; }

        size_t buf_sz = count * 24; if (raw_entries.size() < buf_sz) raw_entries.resize(buf_sz);
        // Retry sekali untuk bulk read; gagal dua kali baru dihitung sebagai kegagalan.
        if (!read_bytes(pid, entries + 0x20, raw_entries.data(), buf_sz) &&
            !read_bytes(pid, entries + 0x20, raw_entries.data(), buf_sz)) {
            clearAimGate(); silentWait("NO_READ", 150000); continue;
        }
        failStreak = 0; // tick berhasil membaca dict, reset hitungan kegagalan

        player_ptrs.clear();
        Vector3 local_pos{0,0,0};
        int32_t local_team = 0;   // dump.cs OB56: Player 0x4b0 = Int32
        uint32_t local_mode = 0;  // dump.cs OB56: Player 0x4b4 = UInt32 TeamModeID
        bool found_local = false, found_team = false;
        bool local_from_cache = false; // STEP-CRASH-2: publish aim gate hanya dari scan fresh
        uintptr_t local_ent = 0;

        for (int32_t i = 0; i < count; i++) {
            size_t off = i * 24; int32_t hash = 0; std::memcpy(&hash, raw_entries.data() + off, 4); if (hash < 0) continue;
            uintptr_t ent = 0; std::memcpy(&ent, raw_entries.data() + off + 0x10, 8); if (!is_valid_ptr(ent)) continue;
            if (get_object_class_name(pid, ent).find("Player") == std::string::npos) continue;

            uint8_t is_local = 0; if (!try_read(pid, ent + 0x4a0, is_local)) continue;
            if (is_local != 0) {
                local_ent = ent;
                if (try_get_player_pos(pid, ent, local_pos)) found_local = true;
                found_team = try_read(pid, ent + 0x4b0, local_team);
                try_read(pid, ent + 0x4b4, local_mode);
            } else { player_ptrs.push_back(ent); }
        }

        // Warna tim lokal (Player.TeamColorStr // 0x8a0 di dump.cs OB56) -> pembanding utama
        std::string local_color;
        if (local_ent) local_color = read_il2cpp_string(pid, read_pointer(pid, local_ent + 0x8a0));

        // Cache entitas lokal: kalau 1 tick gagal baca flag 0x428, pakai data terakhir dulu.
        if (!found_local) {
            if (last_local_ent) {
                local_ent = last_local_ent;
                local_pos = last_local_pos;
                if (local_color.empty()) local_color = last_local_color;
                found_local = true;
                local_from_cache = true;
            } else {
                clearAimGate(); silentWait("NO_LOCAL", 150000); continue;
            }
        } else {
            last_local_ent = local_ent;
            last_local_pos = local_pos;
            if (!local_color.empty()) last_local_color = local_color;
        }

        // Ringkasan tahap + nilai tim lokal, dicetak tiap ~30 tick
        static int bootTick = 0;
        if (bootTick++ % 30 == 0) {
            // std::printf("[DBG_BOOT] pid=%d base=0x%lx static=0x%lx match=0x%lx dict=0x%lx count=%d local=%d players=%zu myT438=%d myMode=%u teamOk=%d myColor=%s\n",
            //             pid, (unsigned long)base, (unsigned long)gf_static, (unsigned long)match_game,
            //             (unsigned long)dict_ptr, count, (int)found_local, player_ptrs.size(),
            //             local_team, local_mode, (int)found_team,
            //             local_color.empty() ? "-" : local_color.c_str());
            // Mentah byte 0x430..0x447 entity lokal untuk memetakan posisi field tim yang sebenarnya
            // if (local_ent) {
            //     uint8_t raw[0x18]{};
            //     if (read_bytes(pid, local_ent + 0x430, raw, sizeof(raw))) {
            //         std::printf("[LOCAL_RAW]");
            //         for (uint8_t b : raw) std::printf(" %02x", b);
            //         std::printf("\n");
            //     }
            // }
            // std::fflush(stdout);
        }

        // --- Matriks kamera POV ---
        Matrix4x4 viewMatrix{}, projMatrix{};
        bool found_matrix = false;
        static const uintptr_t kCamMgrOffsets[] = { 0xd8, 0xd0, 0xe0, 0x168, 0x20 };
        for (uintptr_t cam_off : kCamMgrOffsets) {
            uintptr_t cam_mgr = read_pointer(pid, match_game + cam_off);
            if (!is_valid_ptr(cam_mgr)) continue;

            uintptr_t cam_ptr = read_pointer(pid, cam_mgr + 0x20); // kamera POV aktif
            if (!is_valid_ptr(cam_ptr)) cam_ptr = read_pointer(pid, cam_mgr + 0x10);
            if (!is_valid_ptr(cam_ptr)) continue;

            uintptr_t native_cam = read_pointer(pid, cam_ptr + 0x10);
            if (!is_valid_ptr(native_cam)) native_cam = cam_ptr;

            if (is_valid_ptr(native_cam)) {
                static const uintptr_t kMatrixOffsets[] = { 0x80, 0xC0, 0x2E0, 0x1B0 };
                for (uintptr_t m_off : kMatrixOffsets) {
                    Matrix4x4 rawA{}, rawB{};
                    if (try_read(pid, native_cam + m_off, rawA) &&
                        try_read(pid, native_cam + m_off + 0x40, rawB) &&
                        BlockFinite(rawA) && IsRotationLike(rawA) &&
                        BlockFinite(rawB) &&
                        std::fabs(rawB.m[0][0]) > 0.01f &&
                        std::fabs(rawB.m[1][1]) > 0.01f) {
                        viewMatrix = TransposeM(rawA); // rawA = cameraToWorld -> transpose = view
                        projMatrix = rawB;
                        found_matrix = true;
                        break;
                    }
                }
            }
            if (found_matrix) break;
        }

        // Mode filter berdasarkan warna tim (TeamColorStr // 0x820):
        // STRICT   : warna lokal terbaca -> skip entity dengan warna sama (temen satu tim)
        // FALLBACK : warna lokal kosong   -> skip entity < 8 m (asumsi temen spawn bareng)
        const bool strictColorMode = !local_color.empty();
        static int teamDbgTick = 0;
        const bool teamDbgEnabled = (teamDbgTick++ % 10 == 0); // throttle ~3x/detik

        // AimLine = musuh terdekat (cikal bakal aimbot); ESP Line = semua musuh valid.
        EnemyInfo nearest{"None", 0, {0,0,0}, {0,0,0}, FLT_MAX, 0};
        bool found_enemy = false;
        bool anyEnemy = false;

        // Silent-aim target ala Zytron (scanner_select_target): BUKAN 3D-terdekat, tapi
        // posisi layar kepala paling dekat ke tengah layar/crosshair, dan hanya kalau
        // jarak pixel-nya < radius FOV. bestFovDist mulai dari radius (Zytron: best=FLT_MAX
        // lalu tolak kalau >= config FOV -- efeknya sama).
        float fov_radius = read_fov_radius();
        EnemyInfo fov_target{"None", 0, {0,0,0}, {0,0,0}, FLT_MAX, 0};
        bool fov_found = false;
        float best_fov_dist = fov_radius;

        for (uintptr_t ent : player_ptrs) {
            uint8_t dead = 0; if (!try_read(pid, ent + 0x7c, dead) || dead != 0) continue;

            // Filter state (dump OB56): hp==0 = downed/corpse (IsDead @0x7C belum flip)
            // dan isInZeppelin = masih di pesawat/zeppelin, bukan target ESP valid.
            uint16_t hp = 0;
            bool hp_ok = try_get_player_hp(pid, ent, hp);
            if (hp_ok && hp == 0) continue;
            uint8_t in_zep = 0;
            if (try_read(pid, ent + 0x364, in_zep) && in_zep != 0) continue;

            // Skip invisible (probe BR 2026-12-17): BitArrayBoolean visible di +0xB70/+0xB80
            // (m_Value @obj+0x10). Fase kabin/pesawat: pattern fffffff9/f3 atau fd/fb = hidden
            // dari pemain lokal; berubah jadi all-ones saat terlihat/kena damage. Gagal baca
            // = pertahankan (konservatif, hindari lubang ESP gara-gara read gagal sesaat).
            bool vis_hidden = false;
            {
                const uintptr_t vis_offs[2] = {0xB70, 0xB80};
                for (uintptr_t vo : vis_offs) {
                    uintptr_t vobj = read_pointer(pid, ent + vo);
                    if (!is_valid_ptr(vobj)) continue;
                    uint32_t vbits = 0;
                    if (try_read(pid, vobj + 0x10, vbits) && vbits != 0xFFFFFFFFu) { vis_hidden = true; break; }
                }
            }
            if (vis_hidden) continue;

            Vector3 e_base{}; if (!try_get_player_pos(pid, ent, e_base)) continue;
            float dist = local_pos.DistanceTo(e_base);
            if (!std::isfinite(dist)) continue;
            if (dist <= 1.0f || dist >= 100.0f) continue; // rentang ESP: 1..100 meter

            // Field angka 0x438/0x43c hanya dicatat di log; filter tim pakai warna.
            int32_t enemy_team = 0;
            bool enemyTeamOk = try_read(pid, ent + 0x4b0, enemy_team);
            uint32_t team_mode = 0;
            try_read(pid, ent + 0x4b4, team_mode);
            std::string color = read_il2cpp_string(pid, read_pointer(pid, ent + 0x8a0));

            const char* skipReason = nullptr;
            if (strictColorMode && !color.empty() && color == local_color) skipReason = "SKIP=TEAMMATE";
            else if (!strictColorMode && dist < 8.0f)                    skipReason = "SKIP=NEAR_SPAWN";

            if (teamDbgEnabled) {
                // std::string nmDbg = read_il2cpp_string(pid, read_pointer(pid, ent + 0x4a0));
                // if (nmDbg.empty()) nmDbg = get_object_class_name(pid, ent);
                // std::printf("[TEAM_DBG] %s | T438=%d mode=%u color=%s | MyColor=%s | dist=%.2f | %s\n",
                //             nmDbg.c_str(), enemyTeamOk ? enemy_team : -1, team_mode,
                //             color.empty() ? "-" : color.c_str(),
                //             local_color.empty() ? "-" : local_color.c_str(),
                //             dist, skipReason ? "SKIP" : "KEEP");
                // std::fflush(stdout);
            }
            if (skipReason) continue;

            // Batch 6: scanner tulang hanya sekali setelah match stabil agar tidak bikin stutter tiap 5 detik
            static bool boneScanDone = false;
            static int boneScanDelay = 0;
            if (!boneScanDone && ++boneScanDelay >= 45) {
                boneScanDone = true;
                ScanBones(pid, ent);
            }

            uint32_t xpose = 0;
            try_read(pid, ent + 0x78, xpose);

            // CATATAN: pemilihan nearest + FOV dipindah ke BAWAH, setelah cek postur tulang.
            // Versi lama men-set nearest sebelum cek postur -> musuh berpostur nggak valid
            // (yg kena `continue` di bawah) tetap bisa jadi target silent aim. Itu bug.

            // Semua tulang dihitung SEKALI per musuh per frame (dipakai box + skeleton).
            // Box sekarang dari tulang asli: atas=kepala(0x6a8), bawah=kaki terendah(0x6e0/0x6e8),
            // jadi otomatis ngikutin jongkok/tiarap/jauh (perspektif W2S), bukan hardcoded +1.7m.
            uintptr_t zyt_offsets[] = {0x728, 0x738, 0x730, 0x790, 0x798, 0x7a8, 0x7a0, 0x760, 0x768};
            Vector3 boneWorld[9]{};
            bool boneOk[9]{};
            for (int b = 0; b < 9; b++) boneOk[b] = get_zytron_bone_pos(pid, ent, zyt_offsets[b], boneWorld[b]);

            // Skip render musuh yang tidak valid posturnya (ala daemon FUN_00121d64:
            // kepala harus wajar di atas dada). Bukan raycast tembok — oklusi tembok
            // sejati tidak bisa dideteksi dari baca memori eksternal.
            if (boneOk[0] && boneOk[1] && std::fabs(boneWorld[0].y - boneWorld[1].y) >= 0.55f) continue;

            Vector3 head_pos = boneOk[0] ? boneWorld[0] : Vector3{e_base.x, e_base.y + 1.7f, e_base.z};
            Vector3 foot_pos = e_base;
            if (boneOk[7] && boneOk[8])      foot_pos = boneWorld[7].y < boneWorld[8].y ? boneWorld[7] : boneWorld[8];
            else if (boneOk[7])              foot_pos = boneWorld[7];
            else if (boneOk[8])              foot_pos = boneWorld[8];

            Vector2 sp_head{-1.0f, -1.0f};
            Vector2 sp_foot{-1.0f, -1.0f};
            bool head_ok = found_matrix && WorldToScreen(head_pos, viewMatrix, projMatrix, 1920.0f, 1080.0f, sp_head);
            bool foot_ok = found_matrix && WorldToScreen(foot_pos, viewMatrix, projMatrix, 1920.0f, 1080.0f, sp_foot);

            // hp dibaca sekali di awal loop entity (filter downed/corpse di atas).
            std::string nm = read_il2cpp_string(pid, read_pointer(pid, ent + 0x518)); // OriginalNickName OB56 (+0x4a0 itu bool is_local, bukan nama)
            if (nm.empty()) nm = get_object_class_name(pid, ent);
            nm = sanitize(nm); if (nm.empty()) nm = "UNKNOWN";

            // AimLine fallback: musuh 3D-terdekat di antara yg lolos cek postur.
            if (dist < nearest.distance) {
                Vector3 fallback_aim = e_base;
                if (xpose == 1)      fallback_aim.y += 1.45f;
                else if (xpose == 2) fallback_aim.y += 0.40f;
                else                 fallback_aim.y += 1.62f;

                nearest.distance = dist;
                nearest.pos      = fallback_aim;
                nearest.base     = e_base;
                nearest.name     = nm;
                nearest.health   = hp;
                nearest.base_ent = ent;
                found_enemy      = true;
            }

            // Target silent aim (FOV): jarak pixel posisi layar kepala ke tengah layar
            // (960,540 di basis 1920x1080). Syarat head_ok = W2S sukses (bukan di belakang kamera).
            if (head_ok) {
                float dx = sp_head.x - 960.0f;
                float dy = sp_head.y - 540.0f;
                float screen_dist = std::sqrt(dx * dx + dy * dy);
                if (std::isfinite(screen_dist) && screen_dist < best_fov_dist) {
                    best_fov_dist = screen_dist;
                    fov_target.distance = dist;
                    fov_target.pos      = head_pos;
                    fov_target.base     = e_base;
                    fov_target.name     = nm;
                    fov_target.health   = hp;
                    fov_target.base_ent = ent;
                    fov_found           = true;
                }
            }

            bool emit_boxed = false;
            if (head_ok && foot_ok &&
                sp_head.x >= -240.0f && sp_head.x <= 2160.0f && sp_head.y >= -135.0f && sp_head.y <= 1215.0f &&
                sp_foot.x >= -240.0f && sp_foot.x <= 2160.0f && sp_foot.y >= -135.0f && sp_foot.y <= 1215.0f &&
                sp_head.y < sp_foot.y) {

                // Format ESP: ENEMY|Nama|HP|HeadX|HeadY|FootX|FootY|Jarak
                tickBytes += std::printf("ENEMY|%s|%u|%.1f|%.1f|%.1f|%.1f|%.2f\n",
                            nm.c_str(), hp, sp_head.x, sp_head.y, sp_foot.x, sp_foot.y, dist);
                tickEnemyEmits++;
                emit_boxed = true;
                anyEnemy = true;
            }

            // EKSTRAKSI BONE ZYTRON (9 Titik) — pakai boneWorld/boneOk yang sama dengan box
            int enemyBoneEmits = 0;
            for (int b_idx = 0; b_idx < 9; b_idx++) {
                if (!boneOk[b_idx]) continue;
                Vector2 bone_screen;
                if (found_matrix && WorldToScreen(boneWorld[b_idx], viewMatrix, projMatrix, 1920.0f, 1080.0f, bone_screen)) {
                    tickBytes += std::printf("BONE|%s|%d|%.1f|%.1f\n", nm.c_str(), b_idx, bone_screen.x, bone_screen.y);
                    tickBoneEmits++;
                    enemyBoneEmits++;
                    anyEnemy = true;
                }
            }
            if (emit_boxed) tickBoneDetail.push_back({nm, enemyBoneEmits});

            std::fflush(stdout);
        }

        // Output AimLine (format lama 6 field). Target yg ditampilkan = target FOV kalau ada,
        // fallback ke musuh 3D-terdekat (nearest) biar AimLine tetap jalan di luar FOV.
        {
            const EnemyInfo& aim_line_target = fov_found ? fov_target : nearest;
            bool has_aim_line = fov_found || found_enemy;
            if (has_aim_line) {
                std::string sn = sanitize(aim_line_target.name); if (sn.empty()) sn = "UNKNOWN";
                Vector2 sp{-1.0f, -1.0f};
                bool w2s_ok = found_matrix && WorldToScreen(aim_line_target.pos, viewMatrix, projMatrix, 1920.0f, 1080.0f, sp);

                if (!found_matrix || !w2s_ok)
                    std::printf("%s|%u|NO_CAM|NO_CAM|0.0|%.2f\n", sn.c_str(), aim_line_target.health, aim_line_target.distance);
                else
                    std::printf("%s|%u|%.1f|%.1f|0.0|%.2f\n", sn.c_str(), aim_line_target.health, sp.x, sp.y, aim_line_target.distance);
            }
        }

        // Scanner role (niru Zytron): publish target FOV ke aim thread lewat shared state.
        // Penulisan delta-nya dikerjakan aim_silent_thread_fn (busy-loop), BUKAN di loop 30 FPS ini.
        g_aim_pid.store(pid, std::memory_order_relaxed);
        g_aim_local.store(local_ent, std::memory_order_relaxed);
        g_aim_target.store(fov_found ? fov_target.base_ent : 0, std::memory_order_relaxed);
        g_aim_tick_ns.store(monotonic_ns(), std::memory_order_relaxed);
        // STEP-CRASH-2: dari cache, gate aim tetap MATI (ESP boleh lanjut pakai cache).
        g_aim_target_active.store(fov_found && !local_from_cache, std::memory_order_relaxed);

        // Radius FOV buat buletan di overlay Kotlin (basis 1920x1080, Kotlin yg scale ke layar HP)
        std::printf("FOV|%.1f\n", fov_radius);

        {
            static int fovDbgTick = 0;
            if (fovDbgTick++ % 30 == 0) {
                std::printf("[FOV_DBG] found=%d target=%s screenDist=%.1f radius=%.1f nearest3D=%s dist3D=%.2f matrix=%d\n",
                            fov_found ? 1 : 0,
                            fov_found ? fov_target.name.c_str() : "-",
                            fov_found ? best_fov_dist : -1.0f, fov_radius,
                            found_enemy ? nearest.name.c_str() : "-", nearest.distance,
                            found_matrix ? 1 : 0);
                if (read_debug_enabled()) {
                    std::string detail;
                    for (auto& pr : tickBoneDetail) {
                        if (!detail.empty()) detail += ",";
                        detail += pr.first;
                        detail += ":";
                        detail += std::to_string(pr.second);
                    }
                    std::printf("[TICKDBG] tickMs=%.1f ents=%d kept=%zu enemies=%d bones=%d bytes=%d boxed=[%s]\n",
                                (monotonic_ns() - tick_start_ns) / 1e6,
                                count, player_ptrs.size(), tickEnemyEmits, tickBoneEmits, tickBytes,
                                detail.c_str());
                    std::fflush(stdout);
                }
            }
        }

        // Selalu flush tiap tick; tanpa musuh sama sekali, tunggu beberapa tick baru kirim WAITING.
        static int emptyStreak = 0;
        std::printf("FRAME_END|\n");
        if (!found_enemy && !anyEnemy) {
            if (++emptyStreak >= 12) emit_waiting();
        } else {
            emptyStreak = 0;
        }
        std::fflush(stdout); usleep(33000); // ~30 FPS
    }
    return 0;
}