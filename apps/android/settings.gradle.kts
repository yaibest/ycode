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
}
rootProject.name = "ycode"
include(":app")
