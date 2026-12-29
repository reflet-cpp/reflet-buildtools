import groovy.json.JsonSlurper
import org.gradle.external.javadoc.StandardJavadocDocletOptions

plugins {
  `java-gradle-plugin`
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
val resolvedArtifact: String = (androidMeta["plugin_artifact"] as? String) ?: "reflet-gradle-plugin"
val resolvedPluginId: String = (findProperty("refletPluginId") as? String)?.takeIf { it.isNotBlank() }
  ?: (androidMeta["plugin_id"] as? String)
  ?: "$resolvedGroup.android"
val resolvedVersion: String = (findProperty("refletVersion") as? String)?.takeIf { it.isNotBlank() }
  ?: (androidMeta["version"] as? String)
  ?: (engineMeta["full"] as? String)
  ?: "2026.0.2-alpha.1"

group = resolvedGroup
version = resolvedVersion

java {
  sourceCompatibility = JavaVersion.VERSION_17
  targetCompatibility = JavaVersion.VERSION_17
  withSourcesJar()
  withJavadocJar()
}

tasks.withType<Javadoc>().configureEach {
  (options as StandardJavadocDocletOptions).addStringOption("Xdoclint:none", "-quiet")
}

gradlePlugin {
  website.set("https://github.com/reflet-cpp/reflet-buildtools")
  vcsUrl.set("https://github.com/reflet-cpp/reflet-buildtools.git")
  plugins {
    create("refletAndroid") {
      id = resolvedPluginId
      displayName = "Reflet Android Plugin"
      description = "Integrates KeepSync post-link JNI/R8 synchronization and hermetic cache wiring for Reflet Android apps."
      tags.set(listOf("reflet", "android", "jni", "r8", "keepsync", "cpp"))
      implementationClass = "dev.reflet.gradle.RefletAndroidPlugin"
    }
  }
}

val stagingDir = layout.buildDirectory.dir("staging-deploy")

publishing {
  publications.withType<MavenPublication>().configureEach {
    if (name == "pluginMaven") {
      artifactId = resolvedArtifact
    }
    pom {
      name.set("Reflet Android Gradle Plugin")
      description.set("KeepSync JNI <-> R8 synchronization and hermetic cache support for Reflet Android applications.")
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
    sign(publishing.publications)
  }
}

val cleanStaging by tasks.registering(Delete::class) {
  delete(stagingDir)
}

tasks.named("publishAllPublicationsToCentralStagingRepository") {
  mustRunAfter(cleanStaging)
}

tasks.register<Zip>("packageCentralBundle") {
  group = "publishing"
  description = "Packages the Maven Central staging repository for Sonatype Central Portal upload."
  dependsOn(cleanStaging, "publishAllPublicationsToCentralStagingRepository")
  from(stagingDir) {
    exclude("**/maven-metadata.xml*")
  }
  archiveFileName.set("$resolvedArtifact-$resolvedVersion-central-bundle.zip")
  destinationDirectory.set(layout.buildDirectory.dir("distributions"))
}
