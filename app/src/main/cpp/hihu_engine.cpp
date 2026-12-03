#include <cfloat>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <sys/uio.h>
#include <type_traits>
#include <unistd.h>
#include <vector>
#include <csignal>
#include <algorithm>

constexpr uintptr_t RVA_GAME_FACADE_TYPEINFO = 0xa872380;
constexpr uintptr_t OFFSET_STATIC_FIELDS     = 0xB8;
constexpr uintptr_t MIN_USER_ADDR_64         = 0x1000000000ULL;

struct Vector3 { float x, y, z; float DistanceTo(const Vector3& o) const { float dx=x-o.x, dy=y-o.y, dz=z-o.z; return std::sqrt(dx*dx+dy*dy+dz*dz); } };
struct Vector2 { float x, y; };
struct Vector4 { float x, y, z, w; };
struct Matrix4x4 { float m[4][4]; };
struct EnemyInfo { std::string name; uint16_t health; Vector3 pos; Vector3 base; float distance; };

inline bool is_valid_ptr(uintptr_t ptr) { return ptr >= MIN_USER_ADDR_64; }

bool read_bytes(int pid, uintptr_t remote_addr, void* local_buf, size_t size) {
    if (pid <= 0 || size == 0 || !is_valid_ptr(remote_addr) || local_buf == nullptr) return false;
    if (size > std::numeric_limits<uintptr_t>::max() - remote_addr) return false;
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

uintptr_t get_module_base(int pid, const std::string& module_name) {
    std::ifstream maps("/proc/" + std::to_string(pid) + "/maps");
    if (!maps.is_open()) return 0;
    std::string line; uintptr_t base_addr = 0;
    while (std::getline(maps, line)) {
        if (line.find(module_name) != std::string::npos && line.find("r--p 00000000") != std::string::npos) {
            size_t dash = line.find('-'); if (dash == std::string::npos) continue;
            base_addr = std::strtoull(line.substr(0, dash).c_str(), nullptr, 16);
        }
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

struct W2SDebug {
    float cx = 0, cy = 0, cz = 0, cw = 0;
    float clipX = 0, clipY = 0, clipW = 0;
    float ndcX = 0, ndcY = 0;
};

bool WorldToScreen(Vector3 pos, Matrix4x4 viewMatrix, Matrix4x4 projMatrix, float w, float h, Vector2& out, W2SDebug* dbg = nullptr) {
    // World to Camera Space (Column-Major)
    float cx = pos.x * viewMatrix.m[0][0] + pos.y * viewMatrix.m[0][1] + pos.z * viewMatrix.m[0][2] + viewMatrix.m[0][3];
    float cy = pos.x * viewMatrix.m[1][0] + pos.y * viewMatrix.m[1][1] + pos.z * viewMatrix.m[1][2] + viewMatrix.m[1][3];
    float cz = pos.x * viewMatrix.m[2][0] + pos.y * viewMatrix.m[2][1] + pos.z * viewMatrix.m[2][2] + viewMatrix.m[2][3];
    float cw = pos.x * viewMatrix.m[3][0] + pos.y * viewMatrix.m[3][1] + pos.z * viewMatrix.m[3][2] + viewMatrix.m[3][3];

    if (dbg) { dbg->cx = cx; dbg->cy = cy; dbg->cz = cz; dbg->cw = cw; }

    // Reject objects behind the camera (depth cw < 0.1)
    if (cw < 0.1f) return false;

    // Camera to Clip Space (Projection Matrix)
    float clipX = cx * projMatrix.m[0][0] + cy * projMatrix.m[1][0] + cz * projMatrix.m[2][0] + cw * projMatrix.m[3][0];
    float clipY = cx * projMatrix.m[0][1] + cy * projMatrix.m[1][1] + cz * projMatrix.m[2][1] + cw * projMatrix.m[3][1];
    float clipW = cx * projMatrix.m[0][3] + cy * projMatrix.m[1][3] + cz * projMatrix.m[2][3] + cw * projMatrix.m[3][3];

    if (dbg) { dbg->clipX = clipX; dbg->clipY = clipY; dbg->clipW = clipW; }

    if (clipW < 0.1f) return false;

    float ndcX = clipX / clipW;
    float ndcY = clipY / clipW;

    out.x = (w / 2.0f) * (ndcX + 1.0f);
    out.y = (h / 2.0f) * (1.0f - ndcY);

    if (dbg) { dbg->ndcX = ndcX; dbg->ndcY = ndcY; }

    // Buang titik di luar frustum (musuh di belakang/pinggir) supaya tidak keluar koordinat jutaan.
    if (ndcX < -1.25f || ndcX > 1.25f || ndcY < -1.25f || ndcY > 1.25f) return false;
    if (std::isnan(out.x) || std::isnan(out.y)) return false;
    return true;
}

uintptr_t resolve_game_facade_static(int pid, uintptr_t base) {
    uintptr_t p1 = read_pointer(pid, base + RVA_GAME_FACADE_TYPEINFO); if (!is_valid_ptr(p1)) return 0;
    uintptr_t k = read_pointer(pid, p1); if (!is_valid_ptr(k)) return 0;
    return read_pointer(pid, k + OFFSET_STATIC_FIELDS);
}

void emit_waiting() { std::printf("WAITING|0|0.00|0.00|0.00|0.00\n"); std::fflush(stdout); }
std::string sanitize(const std::string& v) { std::string r; for (char c : v) { if (c == '|' || c == '\n' || c == '\r') r += '_'; else if (c >= 32 && c != 127) r += c; } return r; }

struct CamBlock { uintptr_t off; Matrix4x4 m; };

static bool BlockFinite(const Matrix4x4& m) {
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            if (!std::isfinite(m.m[r][c])) return false;
    return true;
}

static bool BlockSimilar(const Matrix4x4& a, const Matrix4x4& b) {
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            if (std::fabs(a.m[r][c] - b.m[r][c]) > 0.002f) return false;
    return true;
}

static bool IsProjectionLike(const Matrix4x4& m) {
    // Perspektif: m[2][3] kira-kira -1, m[3][3] kira-kira 0, diagonal fov wajar
    return (m.m[2][3] < -0.9f && m.m[2][3] > -1.1f &&
            std::fabs(m.m[3][3]) < 0.05f &&
            std::fabs(m.m[1][1]) > 0.5f && std::fabs(m.m[1][1]) < 3.0f);
}

static bool IsRotationLike(const Matrix4x4& m) {
    auto rowNorm = [](const float* r) { return std::sqrt(r[0]*r[0] + r[1]*r[1] + r[2]*r[2]); };
    float n0 = rowNorm(m.m[0]), n1 = rowNorm(m.m[1]), n2 = rowNorm(m.m[2]);
    if (!(n0 > 0.9f && n0 < 1.1f && n1 > 0.9f && n1 < 1.1f && n2 > 0.9f && n2 < 1.1f)) return false;
    float d01 = m.m[0][0]*m.m[1][0] + m.m[0][1]*m.m[1][1] + m.m[0][2]*m.m[1][2];
    float d02 = m.m[0][0]*m.m[2][0] + m.m[0][1]*m.m[2][1] + m.m[0][2]*m.m[2][2];
    float d12 = m.m[1][0]*m.m[2][0] + m.m[1][1]*m.m[2][1] + m.m[1][2]*m.m[2][2];
    return std::fabs(d01) < 0.05f && std::fabs(d02) < 0.05f && std::fabs(d12) < 0.05f;
}

static void PrintBlock(const char* tag, uintptr_t off, const Matrix4x4& m, const char* note) {
    printf("%s 0x%03lX%s | %+.3f %+.3f %+.3f %+.3f | %+.3f %+.3f %+.3f %+.3f | %+.3f %+.3f %+.3f %+.3f | %+.3f %+.3f %+.3f %+.3f\n",
           tag, off, note ? note : "",
           m.m[0][0], m.m[0][1], m.m[0][2], m.m[0][3],
           m.m[1][0], m.m[1][1], m.m[1][2], m.m[1][3],
           m.m[2][0], m.m[2][1], m.m[2][2], m.m[2][3],
           m.m[3][0], m.m[3][1], m.m[3][2], m.m[3][3]);
    std::fflush(stdout);
}

bool ScanSnapshot(int pid, uintptr_t cam_ptr, const char* tag) {
    if (!is_valid_ptr(cam_ptr)) { printf("[%s] cam invalid\n", tag); std::fflush(stdout); return false; }
    uintptr_t native = read_pointer(pid, cam_ptr + 0x10);
    if (!is_valid_ptr(native)) { printf("[%s] native invalid\n", tag); std::fflush(stdout); return false; }

    printf("[%s] cam=0x%lX native=0x%lX  (putar kamera pelan saat baris ini muncul)\n", tag, cam_ptr, native);
    std::fflush(stdout);

    // Langkah 0x40 = ukuran 1 Matrix4x4, supaya blok tidak saling tumpang tindih
    auto collect = [&](std::vector<CamBlock>& out) {
        for (uintptr_t off = 0x80; off <= 0x500; off += 0x40) {
            Matrix4x4 m{};
            if (!try_read(pid, native + off, m)) continue;
            if (BlockFinite(m)) out.push_back({off, m});
        }
    };

    std::vector<CamBlock> a, b;
    collect(a);
    usleep(700000); // jeda 0.7 detik untuk membedakan blok yang berubah vs konstan
    collect(b);

    for (const auto& ba : a) {
        const CamBlock* bb = nullptr;
        for (const auto& x : b) if (x.off == ba.off) { bb = &x; break; }
        if (!bb) continue;

        if (BlockSimilar(ba.m, bb->m)) {
            if (IsProjectionLike(ba.m))
                PrintBlock("CONST ", ba.off, ba.m, "  <== PROJ?");
        } else {
            PrintBlock("CHG-A ", ba.off, ba.m, IsRotationLike(ba.m) ? "  <== ROT?" : "");
            PrintBlock("CHG-B ", bb->off, bb->m, "");
        }
    }
    return true;
}

static Matrix4x4 TransposeM(const Matrix4x4& a) {
    Matrix4x4 b{};
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            b.m[r][c] = a.m[c][r];
    return b;
}

// Uji satu blok sebagai view matrix: lolos hanya kalau musuh benar-benar di frustum depan.
static bool TestViewCandidate(const Matrix4x4& view, const Vector3& p, const Matrix4x4& proj,
                              float& czOut, float& clipW, float& nx, float& ny) {
    float cx = p.x*view.m[0][0] + p.y*view.m[0][1] + p.z*view.m[0][2] + view.m[0][3];
    float cy = p.x*view.m[1][0] + p.y*view.m[1][1] + p.z*view.m[1][2] + view.m[1][3];
    float cz = p.x*view.m[2][0] + p.y*view.m[2][1] + p.z*view.m[2][2] + view.m[2][3];
    float cw = p.x*view.m[3][0] + p.y*view.m[3][1] + p.z*view.m[3][2] + view.m[3][3];
    if (!std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(cz) || !std::isfinite(cw)) return false;
    if (cw < 0.5f || cw > 2.0f) return false;
    float clipX = cx*proj.m[0][0] + cy*proj.m[1][0] + cz*proj.m[2][0] + cw*proj.m[3][0];
    float clipY = cx*proj.m[0][1] + cy*proj.m[1][1] + cz*proj.m[2][1] + cw*proj.m[3][1];
    float cwClip = cx*proj.m[0][3] + cy*proj.m[1][3] + cz*proj.m[2][3] + cw*proj.m[3][3];
    if (cwClip < 1.0f || cwClip > 80.0f) return false;
    nx = clipX / cwClip; ny = clipY / cwClip;
    if (!std::isfinite(nx) || !std::isfinite(ny)) return false;
    if (fabsf(nx) > 1.0f || fabsf(ny) > 1.0f) return false;
    czOut = cz; clipW = cwClip;
    return true;
}

// Balik cameraToWorld (baris 0..2 rotasi, baris 3 = [tx ty tz 1]) menjadi worldToCamera (view matrix)
bool BuildViewFromCamWorld(const Matrix4x4& mw, Matrix4x4& view) {
    if (std::fabs(mw.m[3][3] - 1.0f) > 0.1f) return false;

    float r0n = std::sqrt(mw.m[0][0]*mw.m[0][0] + mw.m[0][1]*mw.m[0][1] + mw.m[0][2]*mw.m[0][2]);
    float r1n = std::sqrt(mw.m[1][0]*mw.m[1][0] + mw.m[1][1]*mw.m[1][1] + mw.m[1][2]*mw.m[1][2]);
    float r2n = std::sqrt(mw.m[2][0]*mw.m[2][0] + mw.m[2][1]*mw.m[2][1] + mw.m[2][2]*mw.m[2][2]);
    if (r0n < 0.9f || r0n > 1.1f || r1n < 0.9f || r1n > 1.1f || r2n < 0.9f || r2n > 1.1f) return false;

    float tx = mw.m[3][0], ty = mw.m[3][1], tz = mw.m[3][2];

    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) view.m[r][c] = mw.m[c][r]; // R^T
        view.m[r][3] = -(mw.m[0][r]*tx + mw.m[1][r]*ty + mw.m[2][r]*tz);
    }
    view.m[3][0] = 0.0f; view.m[3][1] = 0.0f; view.m[3][2] = 0.0f; view.m[3][3] = 1.0f;
    return true;
}

// Cetak setiap blok 16-float di sekitar base yang lolos uji rotasi ortonormal (kandidat cameraToWorld/localToWorld).
static void DumpRigidBlocks(int pid, uintptr_t base, const char* tag) {
    if (!is_valid_ptr(base)) return;
    for (int64_t off = -0x40; off <= 0x180; off += 0x10) {
        uintptr_t addr = (uintptr_t)((int64_t)base + off);
        Matrix4x4 m{};
        if (!try_read(pid, addr, m)) continue;
        if (IsRotationLike(m)) {
            char tg[80];
            std::snprintf(tg, sizeof(tg), "%s@0x%llX", tag, (unsigned long long)addr);
            PrintBlock(tg, 0, m, " ROT");
        }
    }
}

// dump.cs: CameraControllerBase { Camera +0x30; Transform +0x40; }
// manager+0x40 = CameraControllerBase[]. Tiap controller diikuti rantai Transform yang
// sama seperti try_get_player_pos: tr(+0x40) -> +0x10 -> +0x38 -> posisi +0x90.
static void ScanControllers(int pid, uintptr_t cam_mgr, uintptr_t cam_ptr, const Vector3& local_pos) {
    if (!is_valid_ptr(cam_mgr)) { std::printf("CTRL|mgr invalid\n"); std::fflush(stdout); return; }
    uintptr_t arr = read_pointer(pid, cam_mgr + 0x40);
    if (!is_valid_ptr(arr)) { std::printf("CTRL|arr invalid\n"); std::fflush(stdout); return; }
    int32_t len = 0;
    if (!try_read(pid, arr + 0x18, len) || len <= 0 || len > 64) try_read(pid, arr + 0x10, len);
    if (len <= 0 || len > 64) { std::printf("CTRL|len=%d invalid\n", len); std::fflush(stdout); return; }

    for (int32_t i = 0; i < len; i++) {
        uintptr_t c = read_pointer(pid, arr + 0x20 + i * 8);
        if (!is_valid_ptr(c)) continue;
        uintptr_t cam2 = read_pointer(pid, c + 0x30);
        uintptr_t tr  = read_pointer(pid, c + 0x40);
        if (!is_valid_ptr(tr)) continue;
        uintptr_t q = read_pointer(pid, tr + 0x10);
        uintptr_t r = is_valid_ptr(q) ? read_pointer(pid, q + 0x38) : 0;
        Vector3 tp{};
        bool got = is_valid_ptr(r) && try_read(pid, r + 0x90, tp)
                && std::isfinite(tp.x) && std::isfinite(tp.y) && std::isfinite(tp.z);
        if (!got) continue;
        float d = local_pos.DistanceTo(tp);
        if (d >= 8.0f) continue;
        const char* active = (cam2 == cam_ptr) ? " ACTIVE" : "";
        std::printf("CTRL|i=%d%s|c=0x%lX cam=0x%lX tr=0x%lX q=0x%lX r=0x%lX|pos=%.2f %.2f %.2f|d=%.2f\n",
            i, active, c, cam2, tr, q, r, tp.x, tp.y, tp.z, d);
        DumpRigidBlocks(pid, tr, "TR");
        DumpRigidBlocks(pid, q, "Q");
        DumpRigidBlocks(pid, r, "R");
    }
    std::fflush(stdout);
}

int main(int argc, char** argv) {
    std::signal(SIGPIPE, SIG_IGN);
    const std::string pkg = (argc > 1) ? argv[1] : "com.dts.freefiremax";
    const int viewMode = (argc > 2) ? std::atoi(argv[2]) : 1; // 1=A transpose sebagai view (terbukti benar); 0/2/3 untuk diagnostik
    const float yOffset = (argc > 3) ? static_cast<float>(std::atof(argv[3])) : 1.1f; // argv[3]: offset meter Y ke titik badan (default 1.1)
    int pid = -1; uintptr_t base = 0, gf_static = 0;
    std::vector<uint8_t> raw_entries; std::vector<uintptr_t> player_ptrs;

    while (true) {
        if (pid <= 0 || !process_matches_package(pid, pkg)) { pid = get_pid_by_package(pkg); base = 0; gf_static = 0; if (pid <= 0) { emit_waiting(); usleep(500000); continue; } }
        if (!is_valid_ptr(base)) { base = get_module_base(pid, "libil2cpp.so"); if (!is_valid_ptr(base)) { emit_waiting(); usleep(500000); continue; } }
        if (!is_valid_ptr(gf_static)) { gf_static = resolve_game_facade_static(pid, base); if (!is_valid_ptr(gf_static)) { emit_waiting(); usleep(250000); continue; } }

        uintptr_t match_game = read_pointer(pid, gf_static + 0x8); if (!is_valid_ptr(match_game)) match_game = read_pointer(pid, gf_static + 0x0);
        if (!is_valid_ptr(match_game)) { gf_static = 0; emit_waiting(); usleep(250000); continue; }

        uintptr_t dict_ptr = read_pointer(pid, match_game + 0xc0);
        if (!is_valid_ptr(dict_ptr)) { emit_waiting(); usleep(500000); continue; }
        uintptr_t entries = read_pointer(pid, dict_ptr + 0x18); int32_t count = 0;
        if (!is_valid_ptr(entries) || !try_read(pid, dict_ptr + 0x20, count) || count <= 0 || count > 512) { emit_waiting(); usleep(250000); continue; }

        size_t buf_sz = count * 24; if (raw_entries.size() < buf_sz) raw_entries.resize(buf_sz);
        if (!read_bytes(pid, entries + 0x20, raw_entries.data(), buf_sz)) { emit_waiting(); usleep(150000); continue; }

        player_ptrs.clear(); Vector3 local_pos{0,0,0}; int32_t local_team = 0; bool found_local = false, found_team = false;
        uintptr_t local_ent = 0;

        for (int32_t i = 0; i < count; i++) {
            size_t off = i * 24; int32_t hash = 0; std::memcpy(&hash, raw_entries.data() + off, 4); if (hash < 0) continue;
            uintptr_t ent = 0; std::memcpy(&ent, raw_entries.data() + off + 0x10, 8); if (!is_valid_ptr(ent)) continue;
            if (get_object_class_name(pid, ent).find("Player") == std::string::npos) continue;

            uint8_t is_local = 0; if (!try_read(pid, ent + 0x428, is_local)) continue;
            if (is_local != 0) {
                local_ent = ent;
                if (try_get_player_pos(pid, ent, local_pos)) found_local = true;
                found_team = try_read(pid, ent + 0x438, local_team);
            } else { player_ptrs.push_back(ent); }
        }

        if (!found_local) { emit_waiting(); usleep(150000); continue; }

        // --- KUNCI MATRIKS KAMERA POV (0x28) ---
        Matrix4x4 viewMatrix = {};
        Matrix4x4 projMatrix = {};
        bool found_matrix = false;

        uintptr_t cam_mgr = read_pointer(pid, match_game + 0xd8);

        bool cam_ok = false, native_ok = false, build_ok = false;
        uintptr_t cam_ptr = 0, native_cam = 0;
        float camTx = 0, camTy = 0, camTz = 0;
        Matrix4x4 rawA{}, rawB{};
        if (is_valid_ptr(cam_mgr)) {
            cam_ptr = read_pointer(pid, cam_mgr + 0x20); // kamera POV aktif (0x28 kosong di state ini)
            cam_ok = is_valid_ptr(cam_ptr);
            if (cam_ok) {
                native_cam = read_pointer(pid, cam_ptr + 0x10);
                native_ok = is_valid_ptr(native_cam);
                if (native_ok) {
                    bool r80 = try_read(pid, native_cam + 0x80, rawA);
                    bool rC0 = try_read(pid, native_cam + 0xC0, rawB);
                    if (r80) { camTx = rawA.m[3][0]; camTy = rawA.m[3][1]; camTz = rawA.m[3][2]; }
                    bool ok = false;
                    if (r80 && rC0 && IsRotationLike(rawA)) {
                        if (viewMode == 0) { viewMatrix = rawA; ok = true; }
                        else if (viewMode == 1) { viewMatrix = TransposeM(rawA); ok = true; }
                        else if (viewMode == 2) { ok = BuildViewFromCamWorld(rawA, viewMatrix); }
                        else { Matrix4x4 at = TransposeM(rawA); ok = BuildViewFromCamWorld(at, viewMatrix); }
                    }
                    if (ok) {
                        projMatrix = rawB;
                        build_ok = true;
                        found_matrix = true;
                    }
                }
            }
        }

        static int ctrlTick = 0;
        if (ctrlTick++ % 60 == 0) {
            ScanControllers(pid, cam_mgr, cam_ptr, local_pos);
            if (is_valid_ptr(local_ent)) {
                uintptr_t a = read_pointer(pid, local_ent + 0x58);
                uintptr_t b = is_valid_ptr(a) ? read_pointer(pid, a + 0x10) : 0;
                uintptr_t c2 = is_valid_ptr(b) ? read_pointer(pid, b + 0x38) : 0;
                DumpRigidBlocks(pid, b, "LTRN");
                DumpRigidBlocks(pid, c2, "LMAT");
            }
        }

        EnemyInfo nearest{"None", 0, {0,0,0}, {0,0,0}, FLT_MAX}; bool found_enemy = false;

        for (uintptr_t ent : player_ptrs) {
            uint8_t dead = 0; if (!try_read(pid, ent + 0x7c, dead) || dead != 0) continue;
            int32_t team = 0; try_read(pid, ent + 0x438, team);
            if (local_team != 0 && team == local_team) continue;

            Vector3 e_base{}; if (!try_get_player_pos(pid, ent, e_base)) continue;
            Vector3 e_pos = e_base;

            // Offset Y ke titik badan (default 1.1 m; bisa diubah lewat argv[3])
            e_pos.y += yOffset;

            float dist = local_pos.DistanceTo(e_pos); if (!std::isfinite(dist)) continue;

            if (dist > 1.0f && dist < 200.0f) {
                if (dist < nearest.distance) {
                    uint16_t hp = 0; try_get_player_hp(pid, ent, hp);
                    nearest.distance = dist; nearest.pos = e_pos; nearest.base = e_base;
                    nearest.name = read_il2cpp_string(pid, read_pointer(pid, ent + 0x4a0));
                    nearest.health = hp; found_enemy = true;
                }
            }
        }

        if (found_enemy) {
            std::string sn = sanitize(nearest.name); if (sn.empty()) sn = "UNKNOWN";
            Vector2 sp = {-1.0f, -1.0f};
            W2SDebug dbg;
            bool w2s_ok = false;

            if (found_matrix) {
                w2s_ok = WorldToScreen(nearest.pos, viewMatrix, projMatrix, 1920.0f, 1080.0f, sp, &dbg);
            }

            static int dbgTick = 0;
            if (dbgTick++ % 10 == 0) {
                std::printf("DBG|M=%d|LP=%.1f %.1f %.1f|cam080=%.1f %.1f %.1f|A33=%.3f|E=%.1f %.1f %.1f|BY=%.1f|OFF=%.2f|flags cam=%d native=%d build=%d|cx=%.2f cy=%.2f cz=%.2f cw=%.2f|clX=%.2f clY=%.2f clW=%.2f|ndcX=%.3f ndcY=%.3f|out=%.1f %.1f w2s=%d\n",
                    viewMode,
                    local_pos.x, local_pos.y, local_pos.z,
                    camTx, camTy, camTz,
                    rawA.m[3][3],
                    nearest.pos.x, nearest.pos.y, nearest.pos.z,
                    nearest.base.y, yOffset,
                    (int)cam_ok, (int)native_ok, (int)build_ok,
                    dbg.cx, dbg.cy, dbg.cz, dbg.cw,
                    dbg.clipX, dbg.clipY, dbg.clipW,
                    dbg.ndcX, dbg.ndcY,
                    sp.x, sp.y, (int)w2s_ok);
                std::fflush(stdout);
            }

            static int candTick = 0;
            if (native_ok && candTick++ % 10 == 0) {
                for (uintptr_t off = 0; off <= 0x400; off += 0x10) {
                    Matrix4x4 M{};
                    if (!try_read(pid, native_cam + off, M) || !BlockFinite(M)) continue;
                    float cz = 0, cw2 = 0, nx = 0, ny = 0;
                    if (TestViewCandidate(M, nearest.pos, rawB, cz, cw2, nx, ny))
                        std::printf("CAND|off=0x%03lX|raw|cz=%.2f clW=%.2f ndc=%.3f %.3f\n", (unsigned long)off, cz, cw2, nx, ny);
                    Matrix4x4 T = TransposeM(M);
                    if (TestViewCandidate(T, nearest.pos, rawB, cz, cw2, nx, ny))
                        std::printf("CAND|off=0x%03lX|trp|cz=%.2f clW=%.2f ndc=%.3f %.3f\n", (unsigned long)off, cz, cw2, nx, ny);
                }
                std::fflush(stdout);
            }

            if (!found_matrix || !w2s_ok) {
                std::printf("%s|%u|NO_CAM|NO_CAM|0.0|%.2f\n", sn.c_str(), nearest.health, nearest.distance);
            } else {
                std::printf("%s|%u|%.1f|%.1f|0.0|%.2f\n", sn.c_str(), nearest.health, sp.x, sp.y, nearest.distance);
            }
        } else { emit_waiting(); }
        std::fflush(stdout); usleep(33000); // 30 FPS
    }
    return 0;
}