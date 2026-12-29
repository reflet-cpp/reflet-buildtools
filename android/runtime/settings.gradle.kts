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

// Coordinates (`io.github.reflet-cpp:reflet-android`) are declared in build.gradle.kts; `rootProject.name` is the artifactId
// that composite builds (`includeBuild`) substitute for the Maven dependency.
rootProject.name = "reflet-android"
