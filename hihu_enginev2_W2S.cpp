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
struct EnemyInfo { std::string name; uint16_t health; Vector3 pos; float distance; };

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

bool WorldToScreen(Vector3 pos, Matrix4x4 viewMatrix, Matrix4x4 projMatrix, float w, float h, Vector2& out) {
    // World to Camera Space (Column-Major)
    float cx = pos.x * viewMatrix.m[0][0] + pos.y * viewMatrix.m[0][1] + pos.z * viewMatrix.m[0][2] + viewMatrix.m[0][3];
    float cy = pos.x * viewMatrix.m[1][0] + pos.y * viewMatrix.m[1][1] + pos.z * viewMatrix.m[1][2] + viewMatrix.m[1][3];
    float cz = pos.x * viewMatrix.m[2][0] + pos.y * viewMatrix.m[2][1] + pos.z * viewMatrix.m[2][2] + viewMatrix.m[2][3];
    float cw = pos.x * viewMatrix.m[3][0] + pos.y * viewMatrix.m[3][1] + pos.z * viewMatrix.m[3][2] + viewMatrix.m[3][3];

    // Camera to Clip Space (Projection Matrix)
    float clipX = cx * projMatrix.m[0][0] + cy * projMatrix.m[1][0] + cz * projMatrix.m[2][0] + cw * projMatrix.m[3][0];
    float clipY = cx * projMatrix.m[0][1] + cy * projMatrix.m[1][1] + cz * projMatrix.m[2][1] + cw * projMatrix.m[3][1];
    float clipW = cx * projMatrix.m[0][3] + cy * projMatrix.m[1][3] + cz * projMatrix.m[2][3] + cw * projMatrix.m[3][3];

    if (clipW < 0.1f) return false;

    float ndcX = clipX / clipW;
    float ndcY = clipY / clipW;

    out.x = (w / 2.0f) * (ndcX + 1.0f);
    out.y = (h / 2.0f) * (1.0f - ndcY);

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

int main(int argc, char** argv) {
    std::signal(SIGPIPE, SIG_IGN);
    const std::string pkg = (argc > 1) ? argv[1] : "com.mirzadev.gameil2cpp";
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

        for (int32_t i = 0; i < count; i++) {
            size_t off = i * 24; int32_t hash = 0; std::memcpy(&hash, raw_entries.data() + off, 4); if (hash < 0) continue;
            uintptr_t ent = 0; std::memcpy(&ent, raw_entries.data() + off + 0x10, 8); if (!is_valid_ptr(ent)) continue;
            if (get_object_class_name(pid, ent).find("Player") == std::string::npos) continue;

            uint8_t is_local = 0; if (!try_read(pid, ent + 0x428, is_local)) continue;
            if (is_local != 0) {
                if (try_get_player_pos(pid, ent, local_pos)) found_local = true;
                found_team = try_read(pid, ent + 0x438, local_team);
            } else { player_ptrs.push_back(ent); }
        }

        if (!found_local) { emit_waiting(); usleep(150000); continue; }

        EnemyInfo nearest{"None", 0, {0,0,0}, FLT_MAX}; bool found_enemy = false;

        for (uintptr_t ent : player_ptrs) {
            uint8_t dead = 0; if (!try_read(pid, ent + 0x7c, dead) || dead != 0) continue;
            int32_t team = 0; try_read(pid, ent + 0x438, team);
            if (local_team != 0 && team == local_team) continue;

            Vector3 e_pos{}; if (!try_get_player_pos(pid, ent, e_pos)) continue;
            float dist = local_pos.DistanceTo(e_pos); if (!std::isfinite(dist)) continue;

            if (dist < nearest.distance) {
                uint16_t hp = 0; try_get_player_hp(pid, ent, hp);
                nearest.distance = dist; nearest.pos = e_pos;
                nearest.name = read_il2cpp_string(pid, read_pointer(pid, ent + 0x4a0));
                nearest.health = hp; found_enemy = true;
            }
        }

        if (found_enemy) {
            std::string sn = sanitize(nearest.name); if (sn.empty()) sn = "UNKNOWN";
            Vector2 sp = {-1.0f, -1.0f};
            Matrix4x4 viewMatrix = {};
            Matrix4x4 projMatrix = {};
            bool found_matrix = false;

            // SMART CAMERA MATRIX SCANNER USING ENEMY POSITION PROJECTION
            uintptr_t cam_mgr = read_pointer(pid, match_game + 0xd8);
            if (is_valid_ptr(cam_mgr)) {
                uintptr_t cam_offsets[] = {0x20, 0x28, 0x30};
                for (uintptr_t c_off : cam_offsets) {
                    uintptr_t cam_ptr = read_pointer(pid, cam_mgr + c_off);
                    if (!is_valid_ptr(cam_ptr)) continue;

                    uintptr_t native_offsets[] = {0x10, 0x18, 0x20};
                    for (uintptr_t n_off : native_offsets) {
                        uintptr_t native_cam = read_pointer(pid, cam_ptr + n_off);
                        if (!is_valid_ptr(native_cam)) continue;

                        for (uintptr_t off = 0x100; off <= 0x800; off += 4) {
                            Matrix4x4 testView = {};
                            Matrix4x4 testProj = {};
                            if (try_read(pid, native_cam + off, testView) && try_read(pid, native_cam + off + 0x40, testProj)) {
                                Vector2 testSp = {-1.0f, -1.0f};
                                if (WorldToScreen(nearest.pos, testView, testProj, 1080.0f, 1920.0f, testSp)) {
                                    if (testSp.x >= -200.0f && testSp.x <= 1280.0f && testSp.y >= -200.0f && testSp.y <= 2120.0f) {
                                        sp = testSp;
                                        found_matrix = true;
                                        break;
                                    }
                                }
                            }
                        }
                        if (found_matrix) break;
                    }
                    if (found_matrix) break;
                }
            }

            if (sp.x == -1.0f) {
                std::printf("%s|%u|NO_CAM|NO_CAM|0.0|%.2f\n", sn.c_str(), nearest.health, nearest.distance);
            } else {
                std::printf("%s|%u|%.1f|%.1f|0.0|%.2f\n", sn.c_str(), nearest.health, sp.x, sp.y, nearest.distance);
            }
        } else { emit_waiting(); }
        std::fflush(stdout); usleep(33000); // 30 FPS
    }
    return 0;
}