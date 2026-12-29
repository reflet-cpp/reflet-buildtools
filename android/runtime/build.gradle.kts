import groovy.json.JsonSlurper

plugins {
  // AGP 9.x compiles Kotlin natively; do not apply org.jetbrains.kotlin.android.
  id("com.android.library") version "9.5.3"
  `maven-publish`
  signing
}

@Suppress("UNCHECKED_CAST")
val versionsJson: Map<String, Any?> = run {
  val candidates = listOf(
    file("../../../forma/versions.json"),
    file("../../../reflet/versions.json"),
  )
  val found = candidates.firstOrNull { it.isFile }
  if (found != null) (JsonSlurper().parse(found) as? Map<String, Any?>) ?: emptyMap() else emptyMap()
}
@Suppress("UNCHECKED_CAST")
val androidMeta: Map<String, Any?> = (versionsJson["android"] as? Map<String, Any?>) ?: emptyMap()
@Suppress("UNCHECKED_CAST")
val engineMeta: Map<String, Any?> = (versionsJson["engine"] as? Map<String, Any?>) ?: emptyMap()

val resolvedGroup: String = (findProperty("refletMavenGroup") as? String)?.takeIf { it.isNotBlank() }
  ?: (androidMeta["group"] as? String)
  ?: "io.github.reflet-cpp"
val resolvedArtifact: String = (androidMeta["artifact"] as? String) ?: "reflet-android"
val resolvedVersion: String = (findProperty("refletVersion") as? String)?.takeIf { it.isNotBlank() }
  ?: (androidMeta["version"] as? String)
  ?: (engineMeta["full"] as? String)
  ?: "2026.0.2-alpha.1"
val resolvedCompileSdk: Int = (androidMeta["compile_sdk"] as? Number)?.toInt() ?: 36
val resolvedMinSdk: Int = (androidMeta["min_sdk"] as? Number)?.toInt() ?: 24

group = resolvedGroup
version = resolvedVersion

android {
  namespace = "dev.reflet.runtime"
  compileSdk = resolvedCompileSdk

  defaultConfig {
    minSdk = resolvedMinSdk
    consumerProguardFiles("consumer-rules.pro")
  }

  compileOptions {
    sourceCompatibility = JavaVersion.VERSION_17
    targetCompatibility = JavaVersion.VERSION_17
  }

  buildTypes {
    getByName("release") {
      // Library code is shrunk by the consuming app; the AAR ships unminified with consumer-rules.pro.
      isMinifyEnabled = false
    }
  }

  publishing {
    singleVariant("release") {
      withSourcesJar()
    }
  }
}

val stagingDir = layout.buildDirectory.dir("staging-deploy")

val javadocJar by tasks.registering(Jar::class) {
  archiveClassifier.set("javadoc")
  from(layout.projectDirectory.file("../../LICENSE")) {
    into("META-INF")
  }
  from(layout.projectDirectory.file("../../README.md")) {
    into("META-INF")
  }
}

publishing {
  publications {
    create<MavenPublication>("release") {
      groupId = resolvedGroup
      artifactId = resolvedArtifact
      version = resolvedVersion
      afterEvaluate {
        from(components["release"])
      }
      artifact(javadocJar)
      pom {
        name.set("Reflet Android Runtime")
        description.set("RefletActivity and platform bridges hosting a Reflet native application on Android.")
        url.set("https://github.com/reflet-cpp/reflet-buildtools")
        licenses {
          license {
            name.set("The Apache License, Version 2.0")
            url.set("https://www.apache.org/licenses/LICENSE-2.0.txt")
          }
        }
        developers {
          developer {
            id.set("WeekAhrin")
            name.set("Reflet Contributors")
            url.set("https://github.com/reflet-cpp")
          }
        }
        scm {
          connection.set("scm:git:https://github.com/reflet-cpp/reflet-buildtools.git")
          developerConnection.set("scm:git:ssh://git@github.com/reflet-cpp/reflet-buildtools.git")
          url.set("https://github.com/reflet-cpp/reflet-buildtools")
        }
      }
    }
  }
  repositories {
    maven {
      name = "CentralStaging"
      url = uri(stagingDir)
    }
  }
}

val signingKey = (findProperty("signingKey") as? String)?.takeIf { it.isNotBlank() }
  ?: System.getenv("SIGNING_KEY")?.takeIf { it.isNotBlank() }
val signingPassword = (findProperty("signingPassword") as? String)?.takeIf { it.isNotBlank() }
  ?: System.getenv("SIGNING_PASSWORD") ?: ""

signing {
  isRequired = !signingKey.isNullOrBlank()
  if (!signingKey.isNullOrBlank()) {
    useInMemoryPgpKeys(signingKey, signingPassword)
    sign(publishing.publications["release"])
  }
}

val cleanStaging by tasks.registering(Delete::class) {
  delete(stagingDir)
}

tasks.named("publishReleasePublicationToCentralStagingRepository") {
  mustRunAfter(cleanStaging)
}

tasks.register<Zip>("packageCentralBundle") {
  group = "publishing"
  description = "Packages the Maven Central staging repository for Sonatype Central Portal upload."
  dependsOn(cleanStaging, "publishReleasePublicationToCentralStagingRepository")
  from(stagingDir) {
    exclude("**/maven-metadata.xml*")
  }
  archiveFileName.set("$resolvedArtifact-$resolvedVersion-central-bundle.zip")
  destinationDirectory.set(layout.buildDirectory.dir("distributions"))
}
