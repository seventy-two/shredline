// Shredline for Android. Build it with `make android` from the repo's top:
// that fetches SDL (whose Java this takes too) and gathers the assets
// (fonts, soundfont, codebooks, the demo song), then runs Gradle with
// -Psdl=<SDL's source> -Passets=<the assets folder>.
import java.util.Properties

plugins {
    id("com.android.application")
}

val sdl = providers.gradleProperty("sdl").orNull ?: error("-Psdl=<SDL source folder> (make android sets it)")
val assetsDir = providers.gradleProperty("assets").orNull ?: error("-Passets=<assets folder> (make android sets it)")
val version = file("../../src/version.h").readText().let { Regex("SHREDLINE_VERSION \"([^\"]+)\"").find(it)!!.groupValues[1] }
// versionCode from the version: 1.3.0 is 10300.
val code = version.split(".").map { it.toInt() }.let { it[0] * 10000 + it[1] * 100 + it.getOrElse(2) { 0 } }

android {
    namespace = "io.github.seventytwo.shredline"
    compileSdk = 37
    ndkVersion = "30.0.16248370"
    defaultConfig {
        applicationId = "io.github.seventytwo.shredline"
        minSdk = 26
        targetSdk = 36
        versionCode = code
        versionName = version
        ndk { abiFilters += listOf("arm64-v8a", "x86_64") }
        externalNativeBuild {
            cmake {
                // At most four compiles at once (the PC is in use while it builds).
                arguments += listOf("-DANDROID_STL=c++_static", "-DSDL_SOURCE=$sdl", "-DCMAKE_JOB_POOLS=compile=4", "-DCMAKE_JOB_POOL_COMPILE=compile")
            }
        }
    }
    // A release key of its own, if ~/.gradle/gradle.properties names one
    // (SHREDLINE_STORE_FILE, _STORE_PASSWORD, _KEY_ALIAS, _KEY_PASSWORD).
    val store = providers.gradleProperty("SHREDLINE_STORE_FILE").orNull
    signingConfigs {
        if (store != null) create("release") {
            storeFile = file(store)
            storePassword = providers.gradleProperty("SHREDLINE_STORE_PASSWORD").get()
            keyAlias = providers.gradleProperty("SHREDLINE_KEY_ALIAS").get()
            keyPassword = providers.gradleProperty("SHREDLINE_KEY_PASSWORD").get()
        }
    }
    buildTypes {
        release {
            isMinifyEnabled = false
            if (store != null) signingConfig = signingConfigs.getByName("release")
        }
    }
    sourceSets["main"].java.srcDir("$sdl/android-project/app/src/main/java")
    sourceSets["main"].assets.srcDir(assetsDir)
    externalNativeBuild {
        cmake {
            path = file("CMakeLists.txt")
            version = "3.31.6"
        }
    }
    packaging { jniLibs.useLegacyPackaging = false }
    lint { abortOnError = false }
}
