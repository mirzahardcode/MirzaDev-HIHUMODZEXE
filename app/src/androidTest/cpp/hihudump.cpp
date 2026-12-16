#include <jni.h>
#include <dlfcn.h>
#include <stdio.h>
#include <unistd.h>
#include <fstream>
#include <string>
#include <cstring>
#include <android/log.h>
#include <sys/stat.h>

#define LOG_TAG "HIHU_DUMP"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

// Fungsi IL2Cpp — sama seperti sebelumnya
typedef void* (*il2cpp_domain_get_t)();
typedef void** (*il2cpp_domain_get_assemblies_t)(const void*, size_t*);
typedef void* (*il2cpp_assembly_get_image_t)(const void*);
typedef const char* (*il2cpp_image_get_name_t)(void*);
typedef void* (*il2cpp_class_from_name_t)(const void*, const char*, const char*);
typedef void* (*il2cpp_class_get_field_from_name_t)(void*, const char*);
typedef size_t (*il2cpp_field_get_offset_t)(void*);

il2cpp_domain_get_t il2cpp_domain_get = nullptr;
il2cpp_domain_get_assemblies_t il2cpp_domain_get_assemblies = nullptr;
il2cpp_assembly_get_image_t il2cpp_assembly_get_image = nullptr;
il2cpp_image_get_name_t il2cpp_image_get_name = nullptr;
il2cpp_class_from_name_t il2cpp_class_from_name = nullptr;
il2cpp_class_get_field_from_name_t il2cpp_class_get_field_from_name = nullptr;
il2cpp_field_get_offset_t il2cpp_field_get_offset = nullptr;

void* get_image(const char* image_name) {
    if (!il2cpp_domain_get || !il2cpp_domain_get_assemblies || !il2cpp_assembly_get_image) return nullptr;
    size_t size;
    void* domain = il2cpp_domain_get();
    if (!domain) return nullptr;
    void** assemblies = il2cpp_domain_get_assemblies(domain, &size);
    if (!assemblies) return nullptr;
    for (size_t i = 0; i < size; ++i) {
        void* img = il2cpp_assembly_get_image(assemblies[i]);
        if (!img) continue;
        const char* name = il2cpp_image_get_name(img);
        if (name && strcmp(name, image_name) == 0) return img;
    }
    return nullptr;
}

size_t get_field(const char* img, const char* ns, const char* cls, const char* field) {
    void* image = get_image(img);
    if (!image) return 0;
    void* klass = il2cpp_class_from_name(image, ns, cls);
    if (!klass) return 0;
    void* f = il2cpp_class_get_field_from_name(klass, field);
    if (!f) return 0;
    return il2cpp_field_get_offset(f);
}

void do_dump() {
    LOGI("Menunggu libil2cpp.so dimuat...");

    void* handle = nullptr;
    for (int i = 0; i < 60; i++) {
        handle = dlopen("libil2cpp.so", RTLD_LAZY | RTLD_NOLOAD);
        if (handle) break;
        sleep(1);
    }
    if (!handle) {
        LOGE("libil2cpp.so tidak ditemukan setelah 60 detik!");
        return;
    }

    LOGI("libil2cpp.so ditemukan, resolve fungsi...");

    il2cpp_domain_get = (il2cpp_domain_get_t)dlsym(handle, "il2cpp_domain_get");
    il2cpp_domain_get_assemblies = (il2cpp_domain_get_assemblies_t)dlsym(handle, "il2cpp_domain_get_assemblies");
    il2cpp_assembly_get_image = (il2cpp_assembly_get_image_t)dlsym(handle, "il2cpp_assembly_get_image");
    il2cpp_image_get_name = (il2cpp_image_get_name_t)dlsym(handle, "il2cpp_image_get_name");
    il2cpp_class_from_name = (il2cpp_class_from_name_t)dlsym(handle, "il2cpp_class_from_name");
    il2cpp_class_get_field_from_name = (il2cpp_class_get_field_from_name_t)dlsym(handle, "il2cpp_class_get_field_from_name");
    il2cpp_field_get_offset = (il2cpp_field_get_offset_t)dlsym(handle, "il2cpp_field_get_offset");

    if (!il2cpp_domain_get) {
        LOGE("il2cpp_domain_get tidak ditemukan!");
        return;
    }

    LOGI("Mulai dump...");

    std::ofstream out("/data/local/tmp/HIHUMODZ_OFFSETS.txt");
    if (!out.is_open()) {
        LOGE("Gagal buka file output!");
        return;
    }

    out << "=== HIHUMODZ OFFSETS DUMP ===\n";
    out << "[PLAYER]\n";
    out << "MainCameraTransform: 0x" << std::hex << get_field("Assembly-CSharp.dll", "COW.GamePlay", "Player", "MainCameraTransform") << "\n";
    out << "is_local: 0x" << std::hex << get_field("Assembly-CSharp.dll", "COW.GamePlay", "Player", "is_local") << "\n";
    out << "OriginalNickName: 0x" << std::hex << get_field("Assembly-CSharp.dll", "COW.GamePlay", "Player", "OriginalNickName") << "\n";
    out << "\n[UMA]\n";
    out << "umaData: 0x" << std::hex << get_field("Assembly-CSharp.dll", "UMA", "UMAAvatarBase", "umaData") << "\n";
    out.close();

    chmod("/data/local/tmp/HIHUMODZ_OFFSETS.txt", 0666);
    LOGI("✅ DUMP SELESAI! Lihat: /data/local/tmp/HIHUMODZ_OFFSETS.txt");
}

// Ini yang otomatis jalan pas .so dimuat
__attribute__((constructor))
void init() {
    // Jalankan di thread terpisah biar gak nge-block
    pthread_t t;
    pthread_create(&t, nullptr, [](void*) -> void* {
        sleep(3); // tunggu proses siap
        do_dump();
        return nullptr;
    }, nullptr);
}
