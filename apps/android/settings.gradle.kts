// YCode's Android app (plan 17 step 6; docs/mobile.md "Android"). Versions in gradle/libs.versions.toml, their
// checksums in gradle/verification-metadata.xml.
pluginManagement {
    repositories {
        google()
        mavenCentral()
        gradlePluginPortal()
    }
}
dependencyResolutionManagement {
    repositoriesMode.set(RepositoriesMode.FAIL_ON_PROJECT_REPOS)
    repositories {
        google()
        mavenCentral()
    }
    versionCatalogs { create("kit") { from(files("../../third_party/yremote-kit/android/kit.versions.toml")) } }
}
rootProject.name = "ycode"
include(":app")
// the remote desktop's picture and the files' pages, YRemote's too (docs/mobile.md "远程桌面和文件")
for (m in listOf("engine", "screen", "files")) {
    include(":yremote-$m")
    project(":yremote-$m").projectDir = file("../../third_party/yremote-kit/android/$m")
}
