import org.jetbrains.kotlin.gradle.dsl.JvmTarget

plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "com.floppaminer.android"
    compileSdk = 36
    ndkVersion = "28.2.13676358"

    defaultConfig {
        applicationId = "com.floppaminer.android"
        minSdk = 29
        targetSdk = 36
        versionCode = 2
        versionName = "0.2.0-android"

        ndk {
            abiFilters += "arm64-v8a"
            if (project.findProperty("withX86_64") == "true") abiFilters += "x86_64"
        }
        externalNativeBuild {
            cmake {
                cppFlags += listOf("-std=c++17", "-fexceptions", "-frtti")
                arguments += listOf("-DANDROID_STL=c++_static")
            }
        }
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.31.6"
        }
    }

    buildTypes {
        debug {
            isJniDebuggable = true
        }
        release {
            isMinifyEnabled = false
            isShrinkResources = false
        }
    }

    packaging {
        jniLibs {
            useLegacyPackaging = false
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    buildFeatures {
        buildConfig = true
    }

    lint {
        disable += listOf("ExpiredTargetSdkVersion")
    }
}

kotlin {
    compilerOptions {
        jvmTarget.set(JvmTarget.JVM_17)
    }
}

dependencies {
    implementation("com.google.zxing:core:3.5.4")
    testImplementation("junit:junit:4.13.2")
}

val artifactsDir = rootProject.layout.projectDirectory.dir("artifacts")
val copyDebugApk by tasks.registering(Copy::class) {
    from(layout.buildDirectory.dir("outputs/apk/debug")) { include("*.apk") }
    into(artifactsDir)
    rename { "FloppaMiner-Android10Plus-arm64-debug.apk" }
}
val copyReleaseApk by tasks.registering(Copy::class) {
    from(layout.buildDirectory.dir("outputs/apk/release")) { include("*-unsigned.apk") }
    into(artifactsDir)
    rename { "FloppaMiner-Android10Plus-arm64-release-unsigned.apk" }
}
val zipReleaseSymbols by tasks.registering(Zip::class) {
    from(layout.buildDirectory.dir("intermediates/merged_native_libs/release/mergeReleaseNativeLibs/out/lib"))
    archiveFileName.set("FloppaMiner-Android10Plus-arm64-release-native-symbols.zip")
    destinationDirectory.set(artifactsDir)
}
tasks.matching { it.name == "assembleDebug" }.configureEach { finalizedBy(copyDebugApk) }
tasks.matching { it.name == "assembleRelease" }.configureEach { finalizedBy(copyReleaseApk, zipReleaseSymbols) }
