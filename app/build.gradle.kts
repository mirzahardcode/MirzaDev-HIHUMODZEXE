plugins {
    alias(libs.plugins.android.application)
}

android {
    namespace = "com.mirzadev.hihumodz"
    compileSdk {
        version = release(37)
    }

    defaultConfig {
        applicationId = "com.mirzadev.hihumodz"
        minSdk = 28
        targetSdk = 37
        versionCode = 17
        versionName = "1.8.9"

        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"
        ndk {
            abiFilters += "arm64-v8a"
        }
        externalNativeBuild {
            cmake {
                cppFlags("-O3 -flto")
                abiFilters("arm64-v8a")
            }
        }
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1"
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = true
            isShrinkResources = true
            signingConfig = signingConfigs.getByName("debug")
            proguardFiles(
                getDefaultProguardFile("proguard-android-optimize.txt"),
                "proguard-rules.pro"
            )
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_11
        targetCompatibility = JavaVersion.VERSION_11
    }
    androidResources {
        // App cuma bahasa Indonesia; buang 85 terjemahan locale dari library (appcompat dll)
        localeFilters += listOf("in")
    }
    packaging {
        dex {
            // Trade-off: dex dikompres di APK (file lebih kecil) vs mmap direct (startup lebih cepat)
            useLegacyPackaging = true
        }
        jniLibs {
            useLegacyPackaging = true
        }
        resources {
            excludes += listOf(
                "META-INF/androidx/**",
                "META-INF/com.google.android.material_material.version",
                "META-INF/com/android/build/**",
                "META-INF/kotlinx_coroutines_*.version",
                "META-INF/version-control-info.textproto",
                "DebugProbesKt.bin",
                "kotlin/**"
            )
        }
    }
}

dependencies {
    implementation(libs.androidx.core.ktx)
    implementation(libs.androidx.appcompat)
    testImplementation(libs.junit)
    androidTestImplementation(libs.androidx.espresso.core)
    androidTestImplementation(libs.androidx.junit)
}