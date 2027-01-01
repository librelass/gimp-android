plugins {
    id("com.android.application")
}

android {
    namespace = "org.gimp.android"
    compileSdk = 36

    defaultConfig {
        applicationId = "org.gimp.android"
        minSdk = 29
        targetSdk = 36
        versionCode = 10
        versionName = "3.2.8-android-beta5"

        ndk {
            abiFilters += listOf("arm64-v8a")
        }

        externalNativeBuild {
            cmake {
                arguments += listOf(
                    "-DANDROID_STL=c++_shared",
                    "-DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON",
                    "-DGIMP_SYSROOT=${project.rootDir.parentFile.absolutePath}/sysroot"
                )
                cppFlags += listOf("-std=c++17", "-O2")
                cFlags += listOf("-O2")
            }
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            proguardFiles(
                getDefaultProguardFile("proguard-android-optimize.txt"),
                "proguard-rules.pro"
            )
            signingConfig = signingConfigs.getByName("debug")
        }
        debug {
            isDebuggable = true
            isJniDebuggable = true
        }
    }

    buildFeatures {
        buildConfig = true
    }

    lint {
        checkReleaseBuilds = false
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
        }
    }

    packaging {
        jniLibs {
            // Required on Android 10–16 so libgimp_main.so and libgimp_plugin_*.so
            // are extracted into ApplicationInfo.nativeLibraryDir with exec permissions.
            useLegacyPackaging = true
            // Both jniLibs/arm64-v8a and CMake supply identical copies of these two shared libs.
            pickFirsts += listOf("**/libc++_shared.so", "**/libwayland-server.so")
        }
    }

    androidResources {
        // Don't recompress already-compressed asset archives
        noCompress += listOf("zip", "tar", "xz", "gz", "zst", "xcf", "gih", "gbr", "myb")
    }
}

kotlin {
    compilerOptions {
        jvmTarget.set(org.jetbrains.kotlin.gradle.dsl.JvmTarget.JVM_17)
    }
}

dependencies {
    implementation("androidx.core:core-ktx:1.15.0")
    implementation("androidx.appcompat:appcompat:1.7.0")
    implementation("androidx.documentfile:documentfile:1.0.1")
}
