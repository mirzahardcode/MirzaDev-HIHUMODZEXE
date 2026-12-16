// ============================================================================
//  hihu_aimbot.cpp  —  HIHUMODZ aimbot, head bone, TANPA smoothing
// ----------------------------------------------------------------------------
//  v3: jalur default = CalcLookRotation yang sudah terbukti (byte-per-byte),
//      kalibrasi konvensi dijadikan OPT-IN (-c), filter tim tetap OPT-IN (-t).
//
//  HEAD BONE — hasil disassembly libil2cpp.so (bukan tebakan):
//      Player.get_HeadBoneTransform()   RVA 0x701f37c
//        +0x06c  ldr  x20, [x19, #0xa08]
//      dump.cs:1049448  protected ITransformNode LHICEKMGJOB; // 0xa08
//      TransformNode.<transform>k__BackingField  ->  +0x10
//
//  Offset lain yang sudah dikonfirmasi dari dump.cs:
//      0x03F0  public Transform MainCameraTransform      (kamera pemain lokal)
//      0x007C  IsDead      (get_IsDead @ RVA 0x724b47c baca field 0x7c)
//      0x04A0  public String OriginalNickName
//      0x1AA4  public Quaternion m_CurrentAimRotation
//
//  Root wajib:  su -c "/data/local/tmp/hihu_aimbot com.dts.freefiremax 150 0"
//
//  Flag:
//      -v            verbose tiap 20 tick (d, dh, q, readback)
//      -t            filter tim ON  (pakai 0x438 — BELUM terverifikasi)
//      -c            kalibrasi konvensi quaternion dari matriks kamera (opt-in)
//      -r 0x1AA4     ganti offset rotasi aim
//      -o 0.00       tambahan Y di titik kepala
// ============================================================================

#include <iostream>
#include <fstream>
#include <string>
#include <vector>
#include <unordered_map>
#include <cstring>
#include <cstdint>
#include <cerrno>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <unistd.h>
#include <fcntl.h>
#include <sys/uio.h>
#include <dirent.h>

// ---------------------------------------------------------------- IL2CPP ----
static constexpr uintptr_t RVA_GAME_FACADE_TYPEINFO = 0xA872380;
static constexpr uintptr_t OFFSET_STATIC_FIELDS     = 0xB8;
static constexpr uintptr_t MIN_USER_ADDR_64         = 0x1000000000ULL;

// ---------------------------------------------------------------- MatchGame -
static constexpr uintptr_t MG_PLAYER_DICT = 0xC0;
static constexpr uintptr_t MG_CAM_MGR     = 0xD8;
static constexpr uintptr_t DICT_ENTRIES   = 0x18;
static constexpr uintptr_t DICT_COUNT     = 0x20;
static constexpr uintptr_t DICT_STRIDE    = 24;
static constexpr uintptr_t ENTRY_VALUE    = 0x10;

// ---------------------------------------------------------------- Camera ----
static constexpr uintptr_t CAM_ACTIVE     = 0x20;
static constexpr uintptr_t CAM_NATIVE     = 0x10;
static constexpr uintptr_t CAM_MATRIX     = 0x80;

// ---------------------------------------------------------------- Player -----
static constexpr uintptr_t P_TRANSFORM   = 0x58;
static constexpr uintptr_t P_IS_LOCAL    = 0x428;   // obfuscated bool, dipakai hihu_test
static constexpr uintptr_t P_TEAM_ID     = 0x438;   // BELUM terverifikasi
static constexpr uintptr_t P_IS_DEAD     = 0x7C;    // terverifikasi
static constexpr uintptr_t P_STANCE      = 0x78;
static constexpr uintptr_t P_CAM_TRANS   = 0x3F0;   // MainCameraTransform (verified)
static constexpr uintptr_t P_AIM_ROT     = 0x1AA4;  // m_CurrentAimRotation

// ITransformNode — semua terverifikasi lewat disasm getter
static constexpr uintptr_t P_NODE_ROOT       = 0x6D0;
static constexpr uintptr_t P_NODE_BIP        = 0x6C8;
static constexpr uintptr_t P_NODE_SPINE      = 0x9F0;
static constexpr uintptr_t P_NODE_SHOULDER   = 0x9F8;
static constexpr uintptr_t P_NODE_RIGHT_LEG  = 0xA00;
static constexpr uintptr_t P_NODE_HEAD       = 0xA08;
static constexpr uintptr_t P_NODE_HIPS       = 0xA10;
static constexpr uintptr_t P_NODE_BIP_BONE   = 0xA18;

static constexpr uintptr_t NODE_TRANSFORM = 0x10;
static constexpr uintptr_t TR_NATIVE      = 0x10;
static constexpr uintptr_t TR_MATRIX      = 0x38;
static constexpr uintptr_t TR_POSITION    = 0x90;

// ---------------------------------------------------------------- structs ---
struct Vector3 { float x, y, z; };
struct Quaternion { float x, y, z, w; };

static bool is_valid_ptr(uintptr_t p) {
    return p >= MIN_USER_ADDR_64 && (p >> 32) != 0x70000000ULL;
}
static bool v3_ok(const Vector3& v) {
    if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) return false;
    if (v.x == 0.0f && v.y == 0.0f && v.z == 0.0f) return false;
    if (std::fabs(v.x) > 1.0e5f || std::fabs(v.y) > 1.0e5f || std::fabs(v.z) > 1.0e5f) return false;
    return true;
}

// ---------------------------------------------------------------- I/O -------
static bool read_bytes(int pid, uintptr_t addr, void* buf, size_t size) {
    if (pid <= 0 || size == 0 || !is_valid_ptr(addr) || !buf) return false;
    size_t done = 0;
    while (done < size) {
        iovec li{ static_cast<uint8_t*>(buf) + done, size - done };
        iovec ri{ reinterpret_cast<void*>(addr + done), size - done };
        ssize_t n = process_vm_readv(pid, &li, 1, &ri, 1, 0);
        if (n < 0) { if (errno == EINTR) continue; return false; }
        if (n == 0) return false;
        done += static_cast<size_t>(n);
    }
    return true;
}
static bool write_bytes(int pid, uintptr_t addr, const void* buf, size_t size) {
    if (pid <= 0 || size == 0 || !is_valid_ptr(addr) || !buf) return false;
    iovec li{ const_cast<void*>(buf), size };
    iovec ri{ reinterpret_cast<void*>(addr), size };
    ssize_t n = process_vm_writev(pid, &li, 1, &ri, 1, 0);
    return n == static_cast<ssize_t>(size);
}
template <typename T> static bool rd(int pid, uintptr_t a, T& out) {
    return read_bytes(pid, a, &out, sizeof(T));
}
static uintptr_t rd_ptr(int pid, uintptr_t a) {
    uintptr_t p = 0; rd(pid, a, p); return p;
}

// ---------------------------------------------------------------- process ---
static int find_pid(const std::string& pkg) {
    DIR* d = opendir("/proc"); if (!d) return -1;
    int found = -1; dirent* e;
    while ((e = readdir(d)) != nullptr) {
        if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
        int pid = std::atoi(e->d_name);
        std::ifstream f("/proc/" + std::to_string(pid) + "/cmdline", std::ios::binary);
        if (!f.is_open()) continue;
        std::string cmd; std::getline(f, cmd, '\0');
        if (cmd == pkg) { found = pid; break; }
    }
    closedir(d);
    return found;
}
static uintptr_t module_base(int pid, const std::string& mod) {
    std::ifstream m("/proc/" + std::to_string(pid) + "/maps");
    if (!m.is_open()) return 0;
    std::string line; uintptr_t base = 0;
    while (std::getline(m, line)) {
        if (line.find(mod) == std::string::npos) continue;
        if (line.find("r--p 00000000") == std::string::npos) continue;
        size_t dash = line.find('-');
        if (dash == std::string::npos) continue;
        base = std::strtoull(line.substr(0, dash).c_str(), nullptr, 16);
    }
    return base;
}
static uintptr_t facade_static(int pid, uintptr_t base) {
    uintptr_t p1 = rd_ptr(pid, base + RVA_GAME_FACADE_TYPEINFO);
    if (!is_valid_ptr(p1)) return 0;
    uintptr_t k1 = rd_ptr(pid, p1);
    uintptr_t klass = is_valid_ptr(k1) ? k1 : p1;
    return rd_ptr(pid, klass + OFFSET_STATIC_FIELDS);
}
static std::string class_name(int pid, uintptr_t obj) {
    if (!is_valid_ptr(obj)) return "";
    uintptr_t k = rd_ptr(pid, obj);
    if (!is_valid_ptr(k)) return "";
    uintptr_t n = rd_ptr(pid, k + 0x10);
    if (!is_valid_ptr(n)) return "";
    char b[64]{}; if (!read_bytes(pid, n, b, 63)) return "";
    return std::string(b);
}

// ---------------------------------------------------------------- math ------
static Vector3 vsub(const Vector3& a, const Vector3& b) { return { a.x-b.x, a.y-b.y, a.z-b.z }; }
static float   vlen(const Vector3& v) { return std::sqrt(v.x*v.x + v.y*v.y + v.z*v.z); }
static float   vdot(const Vector3& a, const Vector3& b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
static Vector3 vnorm(const Vector3& v) {
    float l = vlen(v);
    if (l < 1e-6f) return { 0,0,0 };
    return { v.x/l, v.y/l, v.z/l };
}
static Vector3 vcross(const Vector3& a, const Vector3& b) {
    return { a.y*b.z - a.z*b.y, a.z*b.x - a.x*b.z, a.x*b.y - a.y*b.x };
}

// ---------------------------------------------------------------------------
//  CalcLookRotation  —  SAMA PERSIS dengan yang terbukti jalan di hihu_test.cpp
//  (right = up x forward, up = forward x right, matriks -> quaternion)
// ---------------------------------------------------------------------------
static Quaternion CalcLookRotation(Vector3 from, Vector3 to) {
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

// helper opsional buat mode -c
static Quaternion q_norm(Quaternion q) {
    float n = std::sqrt(q.x*q.x + q.y*q.y + q.z*q.z + q.w*q.w);
    if (n < 1e-8f) return { 0,0,0,1 };
    q.x/=n; q.y/=n; q.z/=n; q.w/=n; return q;
}
static Quaternion q_conj(Quaternion q) { return { -q.x, -q.y, -q.z, q.w }; }
static Quaternion q_mul(const Quaternion& a, const Quaternion& b) {
    return { a.w*b.x + a.x*b.w + a.y*b.z - a.z*b.y,
             a.w*b.y - a.x*b.z + a.y*b.w + a.z*b.x,
             a.w*b.z + a.x*b.y - a.y*b.x + a.z*b.w,
             a.w*b.w - a.x*b.x - a.y*b.y - a.z*b.z };
}
static Vector3 q_forward(const Quaternion& q) {
    return {  2.0f*(q.x*q.z + q.w*q.y),
              2.0f*(q.y*q.z - q.w*q.x),
              1.0f - 2.0f*(q.x*q.x + q.y*q.y) };
}
static Quaternion q_between(const Vector3& a, const Vector3& b) {
    Vector3 na = vnorm(a), nb = vnorm(b);
    float d = vdot(na, nb);
    if (d > 0.99999f) return { 0,0,0,1 };
    if (d < -0.99999f) {
        Vector3 ax = std::fabs(na.x) < 0.9f ? vcross(na, {1,0,0}) : vcross(na, {0,1,0});
        ax = vnorm(ax);
        return q_norm({ ax.x, ax.y, ax.z, 0.0f });
    }
    Vector3 c = vcross(na, nb);
    return q_norm({ c.x, c.y, c.z, 1.0f + d });
}

// ---------------------------------------------------------------- memory -----
static bool transform_pos(int pid, uintptr_t tr, Vector3& out) {
    if (!is_valid_ptr(tr)) return false;
    uintptr_t nat = rd_ptr(pid, tr + TR_NATIVE);
    if (!is_valid_ptr(nat)) nat = tr;
    uintptr_t mtx = rd_ptr(pid, nat + TR_MATRIX);
    if (!is_valid_ptr(mtx)) mtx = nat;
    if (!rd(pid, mtx + TR_POSITION, out)) return false;
    return v3_ok(out);
}
static bool bone_pos(int pid, uintptr_t player, uintptr_t off, Vector3& out) {
    uintptr_t node = rd_ptr(pid, player + off);
    if (!is_valid_ptr(node)) return false;
    uintptr_t tr = rd_ptr(pid, node + NODE_TRANSFORM);
    if (!is_valid_ptr(tr)) return false;
    return transform_pos(pid, tr, out);
}
static bool base_pos(int pid, uintptr_t player, Vector3& out) {
    return transform_pos(pid, rd_ptr(pid, player + P_TRANSFORM), out);
}
static uintptr_t native_camera(int pid, uintptr_t mg) {
    uintptr_t mgr = rd_ptr(pid, mg + MG_CAM_MGR);
    if (!is_valid_ptr(mgr)) return 0;
    uintptr_t act = rd_ptr(pid, mgr + CAM_ACTIVE);
    if (!is_valid_ptr(act)) return 0;
    return rd_ptr(pid, act + CAM_NATIVE);
}

// ---------------------------------------------------------------- target -----
static bool target_head(int pid, uintptr_t player, const Vector3& base, int32_t stance,
                        Vector3& out, bool& real_bone) {
    real_bone = false;
    if (bone_pos(pid, player, P_NODE_HEAD, out)) {
        float dy = out.y - base.y;
        if (dy > 0.8f && dy < 2.4f) { real_bone = true; return true; }
    }
    if (bone_pos(pid, player, P_NODE_SHOULDER, out)) {
        float dy = out.y - base.y;
        if (dy > 0.6f && dy < 2.2f) return true;
    }
    out = base;
    if (stance == 1)      out.y += 1.45f;
    else if (stance == 2) out.y += 0.40f;
    else                  out.y += 1.62f;
    return true;
}

int main(int argc, char** argv) {
    std::string pkg = "com.dts.freefiremax";
    float max_dist   = 200.0f;
    float fov_deg    = 0.0f;
    float extra_y    = 0.0f;
    bool  verbose    = false;
    bool  use_team   = false;
    bool  calibrate  = false;          // OPT-IN
    uintptr_t aim_off = P_AIM_ROT;

    int argi = 1;
    if (argi < argc && argv[argi][0] != '-') pkg = argv[argi++];
    if (argi < argc && argv[argi][0] != '-') max_dist = (float)std::atof(argv[argi++]);
    if (argi < argc && argv[argi][0] != '-') fov_deg  = (float)std::atof(argv[argi++]);
    for (; argi < argc; ++argi) {
        if      (!std::strcmp(argv[argi], "-v")) verbose = true;
        else if (!std::strcmp(argv[argi], "-t")) use_team = true;
        else if (!std::strcmp(argv[argi], "-c")) calibrate = true;
        else if (!std::strcmp(argv[argi], "-r") && argi+1 < argc) aim_off = std::strtoull(argv[++argi], nullptr, 0);
        else if (!std::strcmp(argv[argi], "-o") && argi+1 < argc) extra_y = (float)std::atof(argv[++argi]);
    }

    int pid = find_pid(pkg);
    if (pid <= 0) { std::printf("[-] '%s' tidak jalan.\n", pkg.c_str()); return 1; }
    uintptr_t base = module_base(pid, "libil2cpp.so");
    if (!base) { std::printf("[-] gagal base libil2cpp.so. Jalanin sebagai root: su -c ...\n"); return 1; }
    uintptr_t gfs = facade_static(pid, base);
    if (!gfs) { std::printf("[-] GameFacade static gagal.\n"); return 1; }

    std::printf("[+] aimbot v3 pid=%d base=0x%lx headNode=0x%lx aimOff=0x%lx\n",
                pid, (unsigned long)base, (unsigned long)P_NODE_HEAD, (unsigned long)aim_off);
    std::printf("[+] maxDist=%.0f fov=%.0f team=%s calib=%s  (mode: NO SMOOTHING)\n",
                max_dist, fov_deg, use_team ? "ON" : "OFF", calibrate ? "ON" : "OFF");
    std::fflush(stdout);

    std::unordered_map<uintptr_t, bool> known_player;   // cache hanya hasil TRUE
    uintptr_t locked = 0;
    unsigned tick = 0, n_write = 0, n_bone = 0, n_fb = 0;
    bool said_head = false, said_fallback = false;

    Quaternion corr{ 0,0,0,1 };
    bool corr_ready = false;

    uintptr_t last_mg = 0;
    std::time_t last_status = 0;

    while (true) {
        ++tick;

        uintptr_t mg = rd_ptr(pid, gfs + 0x8);
        if (!is_valid_ptr(mg)) mg = rd_ptr(pid, gfs + 0x0);
        if (!is_valid_ptr(mg)) { usleep(150000); continue; }
        if (mg != last_mg) { known_player.clear(); locked = 0; last_mg = mg; }

        uintptr_t dict = rd_ptr(pid, mg + MG_PLAYER_DICT);
        if (!is_valid_ptr(dict)) { usleep(60000); continue; }
        uintptr_t entries = rd_ptr(pid, dict + DICT_ENTRIES);
        int32_t count = 0; rd(pid, dict + DICT_COUNT, count);
        if (!is_valid_ptr(entries) || count <= 0 || count > 512) { usleep(60000); continue; }

        // ---- 1. local player: utamakan flag 0x428, cadangan MainCameraTransform ----
        uintptr_t local = 0, cam_tr = 0;
        Vector3 origin{};
        int32_t local_team = -1;
        int players_seen = 0;

        for (int i = 0; i < count; ++i) {
            uintptr_t ent = rd_ptr(pid, entries + 0x20 + (uintptr_t)i * DICT_STRIDE + ENTRY_VALUE);
            if (!is_valid_ptr(ent)) continue;

            bool pl;
            auto it = known_player.find(ent);
            if (it != known_player.end()) pl = true;
            else {
                pl = class_name(pid, ent).find("Player") != std::string::npos;
                if (pl) known_player[ent] = true;
            }
            if (!pl) continue;
            ++players_seen;

            uint8_t is_local = 0; rd(pid, ent + P_IS_LOCAL, is_local);
            Vector3 p{};
            uintptr_t ct = rd_ptr(pid, ent + P_CAM_TRANS);
            bool has_cam = transform_pos(pid, ct, p);

            if ((is_local || has_cam) && local == 0) {
                local = ent; cam_tr = ct;
                if (has_cam) origin = p;
            }
            if (is_local && has_cam) {           // paling ideal
                local = ent; cam_tr = ct; origin = p;
                break;
            }
        }
        if (!local) { usleep(30000); continue; }
        if (!v3_ok(origin)) {
            Vector3 h{};
            if (bone_pos(pid, local, P_NODE_HEAD, h))      origin = h;
            else if (base_pos(pid, local, h))            { origin = h; origin.y += 1.55f; }
        }
        if (!v3_ok(origin)) { usleep(30000); continue; }

        int32_t team_tmp = 0; rd(pid, local + P_TEAM_ID, team_tmp); local_team = team_tmp;

        // ---- 2. kalibrasi (opsional) ----
        if (calibrate && !corr_ready) {
            Quaternion qs{ 0,0,0,1 };
            if (rd(pid, local + aim_off, qs)) {
                Vector3 fa = vnorm(q_forward(qs));
                uintptr_t ncam = native_camera(pid, mg);
                if (vlen(fa) > 0.5f && is_valid_ptr(ncam)) {
                    float m[16]{};
                    if (read_bytes(pid, ncam + CAM_MATRIX, m, sizeof(m))) {
                        Vector3 cands[4] = { { m[2],  m[6],  m[10] },
                                             { m[8],  m[9],  m[10] },
                                             { -m[2], -m[6], -m[10] },
                                             { -m[8], -m[9], -m[10] } };
                        int best = 0; float bd = -2.0f;
                        for (int i = 0; i < 4; ++i) {
                            Vector3 v = vnorm(cands[i]);
                            if (vlen(v) < 0.5f) continue;
                            float d = vdot(v, fa);
                            if (d > bd) { bd = d; best = i; }
                        }
                        Quaternion c = q_between(fa, vnorm(cands[best]));
                        float ang = 2.0f * std::acos(std::fmin(1.0f, std::fabs(c.w))) * 57.2957795f;
                        std::printf("[CALIB] dot=%.4f sudut=%.2f deg\n", bd, ang);
                        if (ang < 100.0f) { corr = c; corr_ready = true; }
                        else std::printf("[CALIB] kegedean, diabaikan\n");
                        std::fflush(stdout);
                    }
                }
            }
        }

        // ---- 3. musuh terdekat ----
        struct Tgt { uintptr_t p; Vector3 head; Vector3 base; float d; bool real; };
        Tgt best{ 0,{}, {}, 0.0f, false }, lock{ 0,{}, {}, 0.0f, false };
        bool have_best = false, have_lock = false;

        Quaternion cur_q{ 0,0,0,1 };
        rd(pid, local + aim_off, cur_q);
        Vector3 cur_fwd = q_forward(cur_q);
        int cands_n = 0;

        for (int i = 0; i < count; ++i) {
            uintptr_t ent = rd_ptr(pid, entries + 0x20 + (uintptr_t)i * DICT_STRIDE + ENTRY_VALUE);
            if (!is_valid_ptr(ent) || ent == local) continue;

            bool pl;
            auto it = known_player.find(ent);
            if (it != known_player.end()) pl = true;
            else {
                pl = class_name(pid, ent).find("Player") != std::string::npos;
                if (pl) known_player[ent] = true;
            }
            if (!pl) continue;

            uint8_t is_local = 0; rd(pid, ent + P_IS_LOCAL, is_local);
            if (is_local) continue;
            uint8_t dead = 0; rd(pid, ent + P_IS_DEAD, dead);
            if (dead) continue;

            if (use_team) {
                int32_t team = 0; rd(pid, ent + P_TEAM_ID, team);
                if (local_team >= 0 && team == local_team) continue;
            }

            Vector3 bp{};
            if (!base_pos(pid, ent, bp)) continue;
            float d = vlen(vsub(bp, origin));
            if (d <= 0.2f || d > max_dist) continue;

            int32_t stance = 0; rd(pid, ent + P_STANCE, stance);
            Vector3 head{}; bool real = false;
            target_head(pid, ent, bp, stance, head, real);
            if (!v3_ok(head)) continue;
            head.y += extra_y;
            ++cands_n;

            if (ent == locked) { lock = { ent, head, bp, d, real }; have_lock = true; }

            if (fov_deg > 0.0f) {
                Vector3 dir = vnorm(vsub(head, origin));
                float ang = std::acos(std::fmax(-1.0f, std::fmin(1.0f, vdot(dir, cur_fwd)))) * 57.2957795f;
                if (ang > fov_deg) continue;
            }
            if (!have_best || d < best.d) { best = { ent, head, bp, d, real }; have_best = true; }
        }

        if (!have_best) {
            locked = 0;
            std::time_t now = std::time(nullptr);
            if (now != last_status) {
                last_status = now;
                std::printf("[.] slot=%d player=%d musuh=0 local=0x%lx cam=0x%lx\n",
                            count, players_seen, (unsigned long)local, (unsigned long)cam_tr);
                std::fflush(stdout);
            }
            usleep(16000);
            continue;
        }

        if (have_lock && locked != best.p) {
            float dl = vlen(vsub(lock.head, origin));
            if (dl <= best.d + 4.0f) best = lock;
        }
        locked = best.p;

        // ---- 4. aim: CalcLookRotation, langsung ditulis, tanpa smoothing ----
        if (vlen(vsub(best.head, origin)) < 0.35f) { usleep(16000); continue; }

        Quaternion q = CalcLookRotation(origin, best.head);
        if (calibrate && corr_ready) q = q_norm(q_mul(q_conj(corr), q));
        bool ok = write_bytes(pid, local + aim_off, &q, sizeof(Quaternion));
        if (ok) ++n_write;
        if (best.real) ++n_bone; else ++n_fb;

        if (best.real && !said_head) {
            said_head = true;
            std::printf("[HEAD_FOUND] 0xA08 work! dh=%.2f\n", best.head.y - best.base.y);
            std::fflush(stdout);
        }
        if (!best.real && !said_fallback && said_head == false) {
            said_fallback = true;
            std::printf("[FALLBACK] 0xA08 kosong, pakai kaki+stance\n");
            std::fflush(stdout);
        }

        std::time_t now = std::time(nullptr);
        if (verbose && (tick % 20 == 0)) {
            Quaternion back{ 0,0,0,1 };
            rd(pid, local + aim_off, back);
            std::printf("[%5u] e=0x%-9lx d=%.1f dh=%.2f %s w=%d q=(%.2f %.2f %.2f %.2f) back=(%.2f %.2f %.2f %.2f)\n",
                        tick, (unsigned long)best.p, best.d, best.head.y - best.base.y,
                        best.real ? "HEAD" : "FALL", ok ? 1 : 0,
                        q.x, q.y, q.z, q.w, back.x, back.y, back.z, back.w);
            std::fflush(stdout);
        } else if (!verbose && now != last_status) {
            last_status = now;
            std::printf("[.] slot=%d player=%d cand=%d target=0x%lx d=%.1fm %s write=%u\n",
                        count, players_seen, cands_n, (unsigned long)best.p, best.d,
                        best.real ? "HEAD" : "FALL", n_write);
            std::fflush(stdout);
        }

        usleep(8000);
    }
    return 0;
}
