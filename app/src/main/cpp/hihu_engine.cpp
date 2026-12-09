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

constexpr uintptr_t RVA_GAME_FACADE_TYPEINFO = 0xa872380;
constexpr uintptr_t OFFSET_STATIC_FIELDS     = 0xB8;
constexpr uintptr_t MIN_USER_ADDR_64         = 0x1000000000ULL;

struct Vector3 { float x, y, z; float DistanceTo(const Vector3& o) const { float dx=x-o.x, dy=y-o.y, dz=z-o.z; return std::sqrt(dx*dx+dy*dy+dz*dz); } };
struct Vector2 { float x, y; };
struct Matrix4x4 { float m[4][4]; };
struct EnemyInfo { std::string name; uint16_t health; Vector3 pos; Vector3 base; float distance; };

inline bool is_valid_ptr(uintptr_t ptr) {
    return ptr >= MIN_USER_ADDR_64 &&
           (ptr >> 32) != 0x70000000ULL &&
           ptr != 0x7000000038ULL &&
           ptr != 0x7000000028ULL &&
           ptr != 0x7000000018ULL;
}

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
    //    Memakai indeks koneksi EspOverlayView:
    //    Spine: 26, 30, 35, 16, 17, 19, 21 | Bahu: 28, 34 | Pinggul: 37, 39
    // =========================================================================
    struct RelBone { int idx; float dx; float dy; };
    static const RelBone kRelBones[] = {
        {26,  0.00f, 1.68f}, // Kepala
        {30,  0.00f, 1.48f}, // Leher
        {35,  0.00f, 1.32f}, // Dada Atas
        {28, -0.24f, 1.32f}, // Bahu Kiri
        {29, -0.29f, 1.06f}, // Siku Kiri
        {31, -0.32f, 0.82f}, // Tangan Kiri
        {34,  0.24f, 1.32f}, // Bahu Kanan
        {36,  0.29f, 1.06f}, // Siku Kanan
        {38,  0.32f, 0.82f}, // Tangan Kanan
        {16,  0.00f, 1.15f}, // Pusat Dada
        {17,  0.00f, 1.00f}, // Perut
        {19,  0.00f, 0.90f}, // Pinggang
        {21,  0.00f, 0.80f}, // Panggul
        {37, -0.16f, 0.78f}, // Paha Kiri
        {40, -0.17f, 0.42f}, // Betis/Lutut Kiri
        {41, -0.18f, 0.05f}, // Kaki Kiri
        {39,  0.16f, 0.78f}, // Paha Kanan
        {42,  0.17f, 0.42f}, // Betis/Lutut Kanan
        {43,  0.18f, 0.05f}  // Kaki Kanan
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
    const std::string pkg = (argc > 1) ? argv[1] : "com.dts.freefiremax";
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

        if (pid <= 0 || !process_matches_package(pid, pkg)) { pid = get_pid_by_package(pkg); base = 0; gf_static = 0; if (pid <= 0) { silentWait("NO_PID", 500000); continue; } }
        if (!is_valid_ptr(base)) { base = get_module_base(pid, "libil2cpp.so"); if (!is_valid_ptr(base)) { silentWait("NO_BASE", 500000); continue; } }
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
                silentWait("NO_STATIC", 250000); continue;
            }
            gf_static = si.fields;
        }

        uintptr_t match_game = read_pointer(pid, gf_static + 0x8); if (!is_valid_ptr(match_game)) match_game = read_pointer(pid, gf_static + 0x0);
        if (!is_valid_ptr(match_game)) { gf_static = 0; silentWait("NO_MATCH", 250000); continue; }

        uintptr_t dict_ptr = read_pointer(pid, match_game + 0xc0);
        if (!is_valid_ptr(dict_ptr)) { silentWait("NO_DICT", 500000); continue; }
        uintptr_t entries = read_pointer(pid, dict_ptr + 0x18); int32_t count = 0;
        if (!is_valid_ptr(entries) || !try_read(pid, dict_ptr + 0x20, count) || count <= 0 || count > 512) { silentWait("NO_ENTRIES", 250000); continue; }

        size_t buf_sz = count * 24; if (raw_entries.size() < buf_sz) raw_entries.resize(buf_sz);
        // Retry sekali untuk bulk read; gagal dua kali baru dihitung sebagai kegagalan.
        if (!read_bytes(pid, entries + 0x20, raw_entries.data(), buf_sz) &&
            !read_bytes(pid, entries + 0x20, raw_entries.data(), buf_sz)) {
            silentWait("NO_READ", 150000); continue;
        }
        failStreak = 0; // tick berhasil membaca dict, reset hitungan kegagalan

        player_ptrs.clear();
        Vector3 local_pos{0,0,0};
        int32_t local_team = 0;   // dump.cs: Player 0x438 = Int32
        uint32_t local_mode = 0;  // dump.cs: Player 0x43c = UInt32 TeamModeID
        bool found_local = false, found_team = false;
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
                try_read(pid, ent + 0x43c, local_mode);
            } else { player_ptrs.push_back(ent); }
        }

        // Warna tim lokal (Player.TeamColorStr // 0x820 di dump.cs) -> pembanding utama
        std::string local_color;
        if (local_ent) local_color = read_il2cpp_string(pid, read_pointer(pid, local_ent + 0x820));

        // Cache entitas lokal: kalau 1 tick gagal baca flag 0x428, pakai data terakhir dulu.
        if (!found_local) {
            if (last_local_ent) {
                local_ent = last_local_ent;
                local_pos = last_local_pos;
                if (local_color.empty()) local_color = last_local_color;
                found_local = true;
            } else {
                silentWait("NO_LOCAL", 150000); continue;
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
        EnemyInfo nearest{"None", 0, {0,0,0}, {0,0,0}, FLT_MAX};
        bool found_enemy = false;
        bool anyEnemy = false;

        for (uintptr_t ent : player_ptrs) {
            uint8_t dead = 0; if (!try_read(pid, ent + 0x7c, dead) || dead != 0) continue;

            Vector3 e_base{}; if (!try_get_player_pos(pid, ent, e_base)) continue;
            float dist = local_pos.DistanceTo(e_base);
            if (!std::isfinite(dist)) continue;
            if (dist <= 1.0f || dist >= 100.0f) continue; // rentang ESP: 1..100 meter

            // Field angka 0x438/0x43c hanya dicatat di log; filter tim pakai warna.
            int32_t enemy_team = 0;
            bool enemyTeamOk = try_read(pid, ent + 0x438, enemy_team);
            uint32_t team_mode = 0;
            try_read(pid, ent + 0x43c, team_mode);
            std::string color = read_il2cpp_string(pid, read_pointer(pid, ent + 0x820));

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

            Vector3 e_pos = e_base;
            e_pos.y += yOffset;

            // AimLine: simpan musuh terdekat (tidak bergantung apakah terlihat di layar)
            if (dist < nearest.distance) {
                uint16_t hpN = 0;
                bool hpOk = try_get_player_hp(pid, ent, hpN);
                nearest.distance = dist;
                nearest.pos      = e_pos;
                nearest.base     = e_base;
                nearest.name     = read_il2cpp_string(pid, read_pointer(pid, ent + 0x4a0));
                nearest.health   = hpOk ? hpN : 0;
                found_enemy      = true;
            }

            // Batch 3: kepala (e_base + 1.7m) dan kaki (e_base). e_pos (dada) tetap untuk AimLine.
            Vector3 head_pos = e_base; head_pos.y += 1.7f;
            Vector3 foot_pos = e_base;

            Vector2 sp_head{-1.0f, -1.0f};
            Vector2 sp_foot{-1.0f, -1.0f};
            bool head_ok = found_matrix && WorldToScreen(head_pos, viewMatrix, projMatrix, 1920.0f, 1080.0f, sp_head);
            bool foot_ok = found_matrix && WorldToScreen(foot_pos, viewMatrix, projMatrix, 1920.0f, 1080.0f, sp_foot);

            uint16_t hp = 0; try_get_player_hp(pid, ent, hp);
            std::string nm = read_il2cpp_string(pid, read_pointer(pid, ent + 0x4a0));
            if (nm.empty()) nm = get_object_class_name(pid, ent);
            nm = sanitize(nm); if (nm.empty()) nm = "UNKNOWN";

            if (head_ok && foot_ok &&
                sp_head.x >= -240.0f && sp_head.x <= 2160.0f && sp_head.y >= -135.0f && sp_head.y <= 1215.0f &&
                sp_foot.x >= -240.0f && sp_foot.x <= 2160.0f && sp_foot.y >= -135.0f && sp_foot.y <= 1215.0f &&
                sp_head.y < sp_foot.y) {

                // Format ESP: ENEMY|Nama|HP|HeadX|HeadY|FootX|FootY|Jarak
                std::printf("ENEMY|%s|%u|%.1f|%.1f|%.1f|%.1f|%.2f\n",
                            nm.c_str(), hp, sp_head.x, sp_head.y, sp_foot.x, sp_foot.y, dist);
                anyEnemy = true;
            }

            // Ekstraksi array m_bones (+0x28) & WorldToScreen tiap sendi tulang
            std::vector<BoneData> enemy_bones;
            if (found_matrix && try_get_bone_transforms(pid, ent, e_base, viewMatrix, projMatrix, enemy_bones)) {
                for (const auto& b : enemy_bones) {
                    if (b.visible) {
                        std::printf("BONE|%s|%d|%.1f|%.1f\n", nm.c_str(), b.index, b.screenPos.x, b.screenPos.y);
                        anyEnemy = true;
                    }
                }
            }

            std::fflush(stdout);
        }

        // Output AimLine (format lama 6 field) untuk musuh terdekat
        if (found_enemy) {
            std::string sn = sanitize(nearest.name); if (sn.empty()) sn = "UNKNOWN";
            Vector2 sp{-1.0f, -1.0f};
            bool w2s_ok = found_matrix && WorldToScreen(nearest.pos, viewMatrix, projMatrix, 1920.0f, 1080.0f, sp);

            if (!found_matrix || !w2s_ok)
                std::printf("%s|%u|NO_CAM|NO_CAM|0.0|%.2f\n", sn.c_str(), nearest.health, nearest.distance);
            else
                std::printf("%s|%u|%.1f|%.1f|0.0|%.2f\n", sn.c_str(), nearest.health, sp.x, sp.y, nearest.distance);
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