package dev.reflet.gradle;

import java.io.BufferedReader;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Comparator;
import java.util.List;
import java.util.Set;
import java.util.TreeSet;
import org.gradle.api.DefaultTask;
import org.gradle.api.file.ConfigurableFileCollection;
import org.gradle.api.file.DirectoryProperty;
import org.gradle.api.file.RegularFileProperty;
import org.gradle.api.provider.Property;
import org.gradle.api.tasks.Input;
import org.gradle.api.tasks.InputFiles;
import org.gradle.api.tasks.Internal;
import org.gradle.api.tasks.Optional;
import org.gradle.api.tasks.OutputFile;
import org.gradle.api.tasks.TaskAction;

/**
 * Scans linked release native libraries for {@code REFLET_JNI_KEEP} markers and emits R8 keep rules.
 * Prefers the native {@code keepsync} binary (using either an explicit/local config or the bundled
 * {@code META-INF/reflet/reflet_keepsync.toml}) and falls back to an embedded pure-Java scanner.
 */
public abstract class GenerateRefletJniKeepRulesTask extends DefaultTask {
  private static final byte[] MARKER = "REFLET_JNI_KEEP\0".getBytes(StandardCharsets.US_ASCII);
  private static final int MAX_FIELD_LEN = 512;

  @Input
  public abstract Property<String> getJniActivityClass();

  @InputFiles
  @Optional
  public abstract ConfigurableFileCollection getNativeSearchDirs();

  @Internal
  public abstract DirectoryProperty getCacheDir();

  @Internal
  public abstract RegularFileProperty getKeepsyncExecutable();

  @Internal
  public abstract RegularFileProperty getKeepsyncConfig();

  @Internal
  public abstract DirectoryProperty getRefletRootDir();

  @OutputFile
  public abstract RegularFileProperty getOutputFile();

  @OutputFile
  @Optional
  public abstract RegularFileProperty getExtractedConfigFile();

  @TaskAction
  public void generate() throws IOException {
    final File outFile = getOutputFile().get().getAsFile();
    final File parent = outFile.getParentFile();
    if (parent != null && !parent.exists()) {
      Files.createDirectories(parent.toPath());
    }

    final String jniClass = getJniActivityClass().get().trim().replace('.', '/');
    final String dottedClass = jniClass.replace('/', '.');
    final List<File> soFiles = collectNativeLibs(getNativeSearchDirs().getFiles());

    if (soFiles.isEmpty()) {
      writeText(outFile, "# Reflet JNI-R8 sync: no release native .so files found yet.\n");
      return;
    }

    final File keepSyncExe = findKeepSync();
    final File keepSyncConfig = resolveKeepSyncConfig();
    if (keepSyncExe != null && keepSyncConfig != null) {
      final List<String> cmd = new ArrayList<>();
      cmd.add(keepSyncExe.getAbsolutePath());
      cmd.add("emit");
      cmd.add("--config");
      cmd.add(keepSyncConfig.getAbsolutePath());
      cmd.add("--jni-class");
      cmd.add(jniClass);
      cmd.add("--r8-out");
      cmd.add(outFile.getAbsolutePath());
      for (File so : soFiles) {
        cmd.add(so.getAbsolutePath());
      }
      final ProcessBuilder pb = new ProcessBuilder(cmd).redirectErrorStream(true);
      final Process proc = pb.start();
      final StringBuilder output = new StringBuilder();
      try (BufferedReader reader = new BufferedReader(new InputStreamReader(proc.getInputStream(), StandardCharsets.UTF_8))) {
        String line;
        while ((line = reader.readLine()) != null) {
          if (output.length() > 0) {
            output.append('\n');
          }
          output.append(line);
        }
      }
      int exitCode;
      try {
        exitCode = proc.waitFor();
      } catch (InterruptedException e) {
        Thread.currentThread().interrupt();
        throw new IOException("Interrupted waiting for keepsync", e);
      }
      if (exitCode == 0) {
        getLogger().lifecycle("Reflet JNI-R8 sync (KeepSync: {}): {}", keepSyncExe.getName(), output.toString().trim());
        return;
      }
      getLogger().warn("KeepSync exited with {} ({}); falling back to Java scanner", exitCode, output.toString().trim());
    }

    final byte[] javaExportPrefix = ("Java_" + jniClass.replace('/', '_') + "_").getBytes(StandardCharsets.US_ASCII);
    final Set<String> keptMembers = new TreeSet<>();
    final Set<String> javaExports = new TreeSet<>();

    for (File so : soFiles) {
      final byte[] bytes = Files.readAllBytes(so.toPath());
      int pos = 0;
      while (true) {
        final int hit = findSubarray(bytes, MARKER, pos);
        if (hit < 0) {
          break;
        }
        final CString name = readCString(bytes, hit + MARKER.length);
        final CString sig = name != null ? readCString(bytes, name.nextPos) : null;
        final CString member = sig != null ? readCString(bytes, sig.nextPos) : null;
        if (name != null && sig != null && member != null) {
          final String trimmed = member.value.trim();
          if (trimmed.endsWith(";") && !trimmed.contains("{") && !trimmed.contains("}")) {
            keptMembers.add(trimmed);
          }
          pos = member.nextPos;
        } else {
          pos = hit + MARKER.length;
        }
      }

      int epos = 0;
      while (true) {
        final int hit = findSubarray(bytes, javaExportPrefix, epos);
        if (hit < 0) {
          break;
        }
        int end = hit + javaExportPrefix.length;
        final int limit = Math.min(bytes.length, end + MAX_FIELD_LEN);
        while (end < limit && isIdentChar(bytes[end])) {
          end++;
        }
        if (end > hit + javaExportPrefix.length) {
          javaExports.add(new String(bytes, hit, end - hit, StandardCharsets.US_ASCII));
        }
        epos = Math.max(end, hit + javaExportPrefix.length);
      }
    }

    final StringBuilder sb = new StringBuilder();
    sb.append("# Auto-generated by dev.reflet.android plugin — do not edit manually.\n");
    sb.append("# Scanned ").append(soFiles.size()).append(" .so file(s); kept ").append(keptMembers.size())
      .append(" optional ").append(dottedClass).append(" upcall(s).\n");
    if (!javaExports.isEmpty()) {
      sb.append("# Detected Java_ exports:\n");
      for (String exp : javaExports) {
        sb.append("#   ").append(exp).append('\n');
      }
    }
    if (!keptMembers.isEmpty()) {
      sb.append("\n-keepclassmembers class ").append(dottedClass).append(" {\n");
      for (String m : keptMembers) {
        sb.append("  ").append(m).append('\n');
      }
      sb.append("}\n");
    }
    writeText(outFile, sb.toString());
    getLogger().lifecycle("Reflet JNI-R8 sync (Java fallback): scanned {} .so, kept {} upcall method(s) for {}",
        soFiles.size(), keptMembers.size(), dottedClass);
  }

  private File findKeepSync() {
    if (getKeepsyncExecutable().isPresent()) {
      final File explicit = getKeepsyncExecutable().get().getAsFile();
      if (explicit.isFile() && explicit.canExecute()) {
        return explicit;
      }
    }
    final String exeName = System.getProperty("os.name").toLowerCase().contains("win") ? "keepsync.exe" : "keepsync";

    if (getCacheDir().isPresent()) {
      final File cacheRoot = getCacheDir().get().getAsFile();
      final File toolsDir = new File(cacheRoot, "tools/keepsync");
      final File found = findNewestExecutable(toolsDir, exeName);
      if (found != null) {
        return found;
      }
      final File binCandidate = new File(cacheRoot, "bin/" + exeName);
      if (binCandidate.isFile() && binCandidate.canExecute()) {
        return binCandidate;
      }
    }

    final String pathEnv = System.getenv("PATH");
    if (pathEnv != null) {
      for (String entry : pathEnv.split(File.pathSeparator)) {
        if (entry.isBlank()) {
          continue;
        }
        final File cand = new File(entry, exeName);
        if (cand.isFile() && cand.canExecute()) {
          return cand;
        }
      }
    }

    if (getRefletRootDir().isPresent()) {
      final File parent = getRefletRootDir().get().getAsFile().getParentFile();
      if (parent != null) {
        for (String sub : new String[]{
            "keepsync/build/release/" + exeName,
            "keepsync/build/windows-msvc-release/" + exeName,
            "keepsync/build/macos-release/" + exeName
        }) {
          final File cand = new File(parent, sub);
          if (cand.isFile() && cand.canExecute()) {
            return cand;
          }
        }
      }
    }
    return null;
  }

  private File resolveKeepSyncConfig() throws IOException {
    if (getKeepsyncConfig().isPresent()) {
      final File explicit = getKeepsyncConfig().get().getAsFile();
      if (explicit.isFile()) {
        return explicit;
      }
    }
    if (getRefletRootDir().isPresent()) {
      final File cfg = new File(getRefletRootDir().get().getAsFile(), "CMake/reflet_keepsync.toml");
      if (cfg.isFile()) {
        return cfg;
      }
    }
    // Extract bundled schema from plugin JAR so Maven-only consumers need no local checkout.
    try (InputStream in = GenerateRefletJniKeepRulesTask.class.getClassLoader()
        .getResourceAsStream("META-INF/reflet/reflet_keepsync.toml")) {
      if (in != null && getExtractedConfigFile().isPresent()) {
        final File dst = getExtractedConfigFile().get().getAsFile();
        if (dst.getParentFile() != null) {
          Files.createDirectories(dst.getParentFile().toPath());
        }
        Files.copy(in, dst.toPath(), StandardCopyOption.REPLACE_EXISTING);
        return dst;
      }
    }
    return null;
  }

  private static File findNewestExecutable(File root, String exeName) {
    if (root == null || !root.isDirectory()) {
      return null;
    }
    final List<File> hits = new ArrayList<>();
    walkFiles(root, hits);
    return hits.stream()
        .filter(f -> f.getName().equals(exeName) && f.canExecute())
        .sorted(Comparator.comparing(File::getAbsolutePath).reversed())
        .findFirst()
        .orElse(null);
  }

  private static List<File> collectNativeLibs(Set<File> dirs) {
    for (File dir : dirs) {
      if (dir == null || !dir.isDirectory()) {
        continue;
      }
      final List<File> all = new ArrayList<>();
      walkFiles(dir, all);
      final List<File> sos = new ArrayList<>();
      for (File f : all) {
        if (f.getName().endsWith(".so") && !f.getName().equals("libc++_shared.so")) {
          sos.add(f);
        }
      }
      if (!sos.isEmpty()) {
        sos.sort(Comparator.comparing(File::getAbsolutePath));
        return sos;
      }
    }
    return List.of();
  }

  private static void walkFiles(File dir, List<File> out) {
    final File[] entries = dir.listFiles();
    if (entries == null) {
      return;
    }
    Arrays.sort(entries, Comparator.comparing(File::getName));
    for (File e : entries) {
      if (e.isDirectory()) {
        walkFiles(e, out);
      } else if (e.isFile()) {
        out.add(e);
      }
    }
  }

  private static void writeText(File file, String content) throws IOException {
    Files.writeString(file.toPath(), content, StandardCharsets.UTF_8);
  }

  private static final class CString {
    final String value;
    final int nextPos;

    CString(String value, int nextPos) {
      this.value = value;
      this.nextPos = nextPos;
    }
  }

  private static CString readCString(byte[] bytes, int start) {
    int i = start;
    final int limit = Math.min(bytes.length, start + MAX_FIELD_LEN);
    while (i < limit) {
      final int v = bytes[i] & 0xFF;
      if (v == 0) {
        if (i == start) {
          return null;
        }
        return new CString(new String(bytes, start, i - start, StandardCharsets.US_ASCII), i + 1);
      }
      if (v < 0x20 || v > 0x7E) {
        return null;
      }
      i++;
    }
    return null;
  }

  private static int findSubarray(byte[] haystack, byte[] needle, int from) {
    if (needle.length == 0 || from + needle.length > haystack.length) {
      return -1;
    }
    final byte first = needle[0];
    final int maxStart = haystack.length - needle.length;
    for (int i = from; i <= maxStart; i++) {
      if (haystack[i] == first) {
        boolean match = true;
        for (int j = 1; j < needle.length; j++) {
          if (haystack[i + j] != needle[j]) {
            match = false;
            break;
          }
        }
        if (match) {
          return i;
        }
      }
    }
    return -1;
  }

  private static boolean isIdentChar(byte b) {
    final char c = (char) (b & 0xFF);
    return Character.isLetterOrDigit(c) || c == '_' || c == '$';
  }
}
