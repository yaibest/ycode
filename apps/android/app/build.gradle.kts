// The app: Kotlin and Compose for the screens and the system's interfaces only; the connection, the protocol and
// everything parsed from outside are the C library's (build-client/out/android, from tools/build-client.sh android),
// reached through src/main/c/ycc_jni.c.
plugins {
    alias(libs.plugins.android.application)
    alias(libs.plugins.kotlin.compose)
}

val clientOut = rootDir.resolve("../../build-client/out/android")

// The version is YCode's own (CMakeLists.txt's project(ycode VERSION X.Y.Z) and YCODE_PRERELEASE, as tools/version.sh
// reads them): one tag releases every platform at one version. versionCode from it, a preview's before its release's:
// X.Y.Z-beta.N -> X*1000000 + Y*10000 + Z*100 + N, X.Y.Z -> ... + 99.
val cmake = rootDir.resolve("../../CMakeLists.txt").readText()
val versionNumber = Regex("""project\(ycode VERSION ([0-9]+)\.([0-9]+)\.([0-9]+)""").find(cmake)?.groupValues
    ?: error("no project(ycode VERSION ...) in CMakeLists.txt")
val prerelease = Regex("""set\(YCODE_PRERELEASE "([0-9A-Za-z.-]*)"\)""").find(cmake)?.groupValues?.get(1) ?: ""
val ycodeVersion = versionNumber.drop(1).joinToString(".") + if (prerelease.isNotEmpty()) "-$prerelease" else ""
val ycodeVersionCode = versionNumber.drop(1).map { it.toInt() }.let { (a, b, c) -> a * 1_000_000 + b * 10_000 + c * 100 } +
    (if (prerelease.isEmpty()) 99 else (Regex("""([0-9]+)$""").find(prerelease)?.value?.toInt() ?: 0).coerceIn(0, 98))

// Release signing from the environment (CI: the release workflow's secrets); none set, the release build is unsigned.
val keystore = System.getenv("YCODE_ANDROID_KEYSTORE")?.takeIf { it.isNotEmpty() }

android {
    namespace = "best.yai.ycode"
    compileSdk {
        version = release(37) { minorApiLevel = 1 }
    }
    ndkVersion = "28.2.13676358"

    defaultConfig {
        applicationId = "best.yai.ycode"
        minSdk = 26
        targetSdk = 36
        versionCode = ycodeVersionCode
        versionName = ycodeVersion
        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"
        ndk { abiFilters += listOf("arm64-v8a", "x86_64") }
        externalNativeBuild {
            cmake { arguments += listOf("-DYCC_OUT=${clientOut.absolutePath}") }
        }
    }

    signingConfigs {
        if (keystore != null) create("release") {
            storeFile = file(keystore)
            storePassword = System.getenv("YCODE_ANDROID_KEYSTORE_PASSWORD")
            keyAlias = System.getenv("YCODE_ANDROID_KEY_ALIAS")
            keyPassword = System.getenv("YCODE_ANDROID_KEY_PASSWORD")
        }
    }

    buildTypes {
        release {
            if (keystore != null) signingConfig = signingConfigs.getByName("release")
            isMinifyEnabled = true
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"), "proguard-rules.pro")
        }
    }
    buildFeatures {
        compose = true
        buildConfig = true
    }
    externalNativeBuild {
        cmake { path = file("src/main/c/CMakeLists.txt") }
    }
    packaging { jniLibs { useLegacyPackaging = false } }
}

kotlin { jvmToolchain(21) }

dependencies {
    implementation(project(":yremote-screen"))
    implementation(project(":yremote-files"))
    implementation(platform(libs.compose.bom))
    implementation(libs.compose.ui)
    implementation(libs.compose.material3)
    implementation(libs.compose.icons)
    implementation(libs.core.ktx)
    implementation(libs.activity.compose)
    implementation(libs.lifecycle.process)
    implementation(libs.lifecycle.runtime.compose)
    implementation(libs.navigation3.ui)
    implementation(libs.navigation3.runtime)
    implementation(libs.adaptive.layout)
    implementation(libs.adaptive.navigation3)
    implementation(libs.markdown.m3)
    implementation(libs.termlib)
    implementation(libs.camera.camera2)
    implementation(libs.camera.lifecycle)
    implementation(libs.camera.view)
    implementation(libs.zxing.core)
    debugImplementation(libs.compose.tooling)

    androidTestImplementation(platform(libs.compose.bom))
    androidTestImplementation(libs.compose.test)
    androidTestImplementation(libs.androidx.test.ext)
    androidTestImplementation(libs.androidx.test.runner)
    debugImplementation(libs.compose.test.manifest)
}
