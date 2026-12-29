package dev.reflet.gradle;

import org.gradle.api.file.DirectoryProperty;
import org.gradle.api.file.RegularFileProperty;
import org.gradle.api.provider.Property;

/**
 * Configuration DSL for the {@code dev.reflet.android} Gradle plugin.
 */
public abstract class RefletAndroidExtension {
  /** Whether post-link JNI &lt;-&gt; R8 synchronization is enabled. Defaults to {@code true}. */
  public abstract Property<Boolean> getEnabled();

  /** JNI activity class (slash-separated internal name) scanned for upcall keep rules. */
  public abstract Property<String> getJniActivityClass();

  /** Active Reflet cache root (project-local hermetic directory or global cache). */
  public abstract DirectoryProperty getCacheDir();

  /** Optional explicit override path to the {@code keepsync} executable. */
  public abstract RegularFileProperty getKeepsyncExecutable();

  /** Optional explicit override path to {@code reflet_keepsync.toml}. */
  public abstract RegularFileProperty getKeepsyncConfig();

  /** Optional path to a local Reflet engine source checkout. */
  public abstract DirectoryProperty getRefletRootDir();
}
