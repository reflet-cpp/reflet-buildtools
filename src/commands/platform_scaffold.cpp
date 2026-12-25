#include "commands/platform_scaffold.h"

#include "github/toolchain_versions.h"
#include "platform/paths.h"

#include <algorithm>
#include <cctype>
#include <system_error>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;

    bool writeFile(const fs::path& project_dir,
                   std::string_view rel_path,
                   std::string_view content,
                   std::vector<std::string>& created_out,
                   std::string& err_out) {
      const fs::path target = project_dir / fs::path(rel_path);
      if (!writeAllText(target, content)) {
        err_out = "Failed to write " + pathToUtf8(target);
        return false;
      }
      created_out.emplace_back(rel_path);
      return true;
    }

    std::string orgToPath(std::string_view org) {
      std::string out(org);
      for (char& c : out) {
        if (c == '.') {
          c = '/';
        }
      }
      return out;
    }

    std::string orgToJniPrefix(std::string_view org) {
      std::string out(org);
      for (char& c : out) {
        if (c == '.') {
          c = '_';
        }
      }
      return out;
    }

    std::string sanitizePkgSegment(std::string_view raw) {
      std::string out;
      for (const unsigned char c : raw) {
        if (std::isalnum(c)) {
          out.push_back(static_cast<char>(std::tolower(c)));
        }
      }
      if (out.empty()) {
        out = "app";
      }
      if (std::isdigit(static_cast<unsigned char>(out.front()))) {
        out.insert(out.begin(), 'a');
      }
      return out;
    }

    int detectAndroidCompileSdk(const std::string& sdk_dir) {
      if (sdk_dir.empty()) {
        return 35;
      }
      int best = 0;
      std::error_code ec;
      const fs::path pdir = fs::path(sdk_dir) / "platforms";
      if (fs::is_directory(pdir, ec) && !ec) {
        for (const auto& entry : fs::directory_iterator(pdir, ec)) {
          const std::string name = pathToUtf8(entry.path().filename());
          if (!name.starts_with("android-")) {
            continue;
          }
          const std::string num_str = name.substr(8);
          bool all_digits = !num_str.empty();
          for (char c : num_str) {
            if (!std::isdigit(static_cast<unsigned char>(c))) {
              all_digits = false;
              break;
            }
          }
          if (all_digits) {
            const int api = std::atoi(num_str.c_str());
            if (api > best) {
              best = api;
            }
          }
        }
      }
      return (best >= 34) ? best : 35;
    }

    std::string detectAndroidSdkDir() {
      std::string sdk = std::string(trimView(getEnvVar("ANDROID_HOME")));
      if (sdk.empty()) {
        sdk = std::string(trimView(getEnvVar("ANDROID_SDK_ROOT")));
      }
      if (!sdk.empty()) {
        return sdk;
      }
      const fs::path h = homeDir();
      std::error_code ec;
      for (const fs::path& cand :
           {h / "Android" / "Sdk", h / "Library" / "Android" / "sdk", cacheDir() / "Android" / "Sdk"}) {
        if (!h.empty() && fs::is_directory(cand, ec) && !ec) {
          return pathToUtf8(cand);
        }
        ec.clear();
      }
      return {};
    }

    bool isNumericDotted(std::string_view s) noexcept {
      if (s.empty() || s.front() == '.' || s.back() == '.') {
        return false;
      }
      bool has_digit = false;
      for (char ch : s) {
        if (ch >= '0' && ch <= '9') {
          has_digit = true;
        } else if (ch != '.') {
          return false;
        }
      }
      return has_digit;
    }

    std::string detectAndroidCmakeVersion(const std::string& sdk_dir) {
      if (sdk_dir.empty()) {
        return {};
      }
      std::error_code ec;
      const fs::path cmake_dir = fs::path(sdk_dir) / "cmake";
      if (!fs::is_directory(cmake_dir, ec) || ec) {
        return {};
      }
      std::string best_modern;
      std::string best_any;
      for (const auto& entry : fs::directory_iterator(cmake_dir, ec)) {
        if (!entry.is_directory(ec) || ec) {
          ec.clear();
          continue;
        }
        const std::string ver = pathToUtf8(entry.path().filename());
        if (!isNumericDotted(ver)) {
          continue;
        }
        if (best_any.empty() || compareDottedVersion(ver, best_any) > 0) {
          best_any = ver;
        }
        if (compareDottedVersion(ver, "3.28") >= 0 &&
            (best_modern.empty() || compareDottedVersion(ver, best_modern) > 0)) {
          best_modern = ver;
        }
      }
      return best_modern.empty() ? best_any : best_modern;
    }

    std::string detectAndroidNdkVersion(const std::string& sdk_dir) {
      if (sdk_dir.empty()) {
        return {};
      }
      std::error_code ec;
      const fs::path ndk_dir = fs::path(sdk_dir) / "ndk";
      if (!fs::is_directory(ndk_dir, ec) || ec) {
        return {};
      }
      std::string best;
      for (const auto& entry : fs::directory_iterator(ndk_dir, ec)) {
        if (!entry.is_directory(ec) || ec) {
          ec.clear();
          continue;
        }
        const std::string ver = pathToUtf8(entry.path().filename());
        if (!isNumericDotted(ver)) {
          continue;
        }
        const fs::path tc = entry.path() / "build" / "cmake" / "android.toolchain.cmake";
        if (!fs::is_regular_file(tc, ec) || ec) {
          ec.clear();
          continue;
        }
        if (best.empty() || compareDottedVersion(ver, best) > 0) {
          best = ver;
        }
      }
      return best;
    }

    bool scaffoldAndroid(const fs::path& project_dir,
                         const PlatformScaffoldOptions& opts,
                         std::vector<std::string>& created,
                         std::string& err_out) {
      const std::string slug = sanitizePkgSegment(opts.name);
      const std::string pkg = opts.org + "." + slug;
      const std::string pkg_path = orgToPath(pkg);
      const std::string jni_pkg = orgToJniPrefix(pkg);
      const std::string lib_name = projectSlug(opts.name);
      const std::string sdk_dir = detectAndroidSdkDir();
      const int compile_sdk = detectAndroidCompileSdk(sdk_dir);
      const int target_sdk = compile_sdk;
      const std::string cmake_ver = detectAndroidCmakeVersion(sdk_dir);
      const std::string ndk_ver = detectAndroidNdkVersion(sdk_dir);
      if (opts.gradle_version.empty() || opts.agp_version.empty()) {
        err_out = "Missing resolved Gradle/AGP versions (check reflet-registry/toolchains.json or network access).";
        return false;
      }
      const std::string& agp_ver = opts.agp_version;
      const std::string& kotlin_ver = opts.kotlin_version;
      const bool agp_builtin_kotlin = semverMajor(agp_ver) >= 9;
      if (!agp_builtin_kotlin && kotlin_ver.empty()) {
        err_out = "Missing resolved Kotlin version required for AGP < 9.";
        return false;
      }

      if (!writeFile(project_dir, "android/settings.gradle.kts",
                     "pluginManagement {\n"
                     "  repositories {\n"
                     "    google()\n"
                     "    mavenCentral()\n"
                     "    gradlePluginPortal()\n"
                     "  }\n"
                     "}\n"
                     "dependencyResolutionManagement {\n"
                     "  repositoriesMode.set(RepositoriesMode.FAIL_ON_PROJECT_REPOS)\n"
                     "  repositories {\n"
                     "    google()\n"
                     "    mavenCentral()\n"
                     "  }\n"
                     "}\n"
                     "rootProject.name = \"" +
                         opts.name +
                         "\"\n"
                         "include(\":app\")\n",
                     created, err_out)) {
        return false;
      }

      std::string root_plugins =
          "plugins {\n"
          "  id(\"com.android.application\") version \"" +
          agp_ver + "\" apply false\n";
      if (!agp_builtin_kotlin) {
        root_plugins += "  id(\"org.jetbrains.kotlin.android\") version \"" + kotlin_ver + "\" apply false\n";
      }
      root_plugins += "}\n";
      if (!writeFile(project_dir, "android/build.gradle.kts", root_plugins, created, err_out)) {
        return false;
      }

      if (!writeFile(project_dir, "android/gradle.properties",
                     "org.gradle.jvmargs=-Xmx2048m -Dfile.encoding=UTF-8\n"
                     "android.useAndroidX=true\n"
                     "kotlin.code.style=official\n"
                     "android.nonTransitiveRClass=true\n",
                     created, err_out)) {
        return false;
      }

      std::string app_gradle =
          "plugins {\n"
          "  id(\"com.android.application\")\n";
      if (!agp_builtin_kotlin) {
        app_gradle += "  id(\"org.jetbrains.kotlin.android\")\n";
      }
      app_gradle +=
          "}\n\n"
          "android {\n"
          "  namespace = \"" +
          pkg +
          "\"\n"
          "  compileSdk = " +
          std::to_string(compile_sdk) + "\n";
      if (!ndk_ver.empty()) {
        app_gradle += "  ndkVersion = \"" + ndk_ver + "\"\n";
      }
      app_gradle +=
          "\n"
          "  defaultConfig {\n"
          "    applicationId = \"" +
          pkg +
          "\"\n"
          "    minSdk = 24\n"
          "    targetSdk = " +
          std::to_string(target_sdk) +
          "\n"
          "    versionCode = 1\n"
          "    versionName = \"0.1.0\"\n"
          "    ndk {\n"
          "      abiFilters += listOf(\"arm64-v8a\")\n"
          "    }\n"
          "    externalNativeBuild {\n"
          "      cmake {\n"
          "        arguments += listOf(\"-DANDROID_STL=c++_shared\")\n"
          "      }\n"
          "    }\n"
          "  }\n\n"
          "  externalNativeBuild {\n"
          "    cmake {\n"
          "      path = file(\"../../CMakeLists.txt\")\n";
      if (!cmake_ver.empty()) {
        app_gradle += "      version = \"" + cmake_ver + "\"\n";
      }
      app_gradle +=
          "    }\n"
          "  }\n\n"
          "  compileOptions {\n"
          "    sourceCompatibility = JavaVersion.VERSION_17\n"
          "    targetCompatibility = JavaVersion.VERSION_17\n"
          "  }\n";
      if (!agp_builtin_kotlin) {
        app_gradle +=
            "  kotlinOptions {\n"
            "    jvmTarget = \"17\"\n"
            "  }\n";
      }
      app_gradle += "}\n";
      if (!writeFile(project_dir, "android/app/build.gradle.kts", app_gradle, created, err_out)) {
        return false;
      }

      std::string dist_url = opts.gradle_download_url;
      if (dist_url.empty()) {
        err_out =
            "Missing Gradle distribution URL (check reflet-registry/toolchains.json or run `reflet platform update`).";
        return false;
      }
      if (const std::size_t pos = dist_url.find("://"); pos != std::string::npos) {
        dist_url.replace(pos, 3, "\\://");
      }
      if (!writeFile(project_dir, "android/gradle/wrapper/gradle-wrapper.properties",
                     "distributionBase=GRADLE_USER_HOME\n"
                     "distributionPath=wrapper/dists\n"
                     "distributionUrl=" +
                         dist_url +
                         "\n"
                         "networkTimeout=10000\n"
                         "validateDistributionUrl=true\n"
                         "zipStoreBase=GRADLE_USER_HOME\n"
                         "zipStorePath=wrapper/dists\n",
                     created, err_out)) {
        return false;
      }

      if (!sdk_dir.empty()) {
        std::string escaped = sdk_dir;
        std::replace(escaped.begin(), escaped.end(), '\\', '/');
        if (!writeFile(project_dir, "android/local.properties", "sdk.dir=" + escaped + "\n", created, err_out)) {
          return false;
        }
      }

      const std::string perm = opts.ota ? "  <uses-permission android:name=\"android.permission.INTERNET\" />\n" : "";
      if (!writeFile(project_dir, "android/app/src/main/AndroidManifest.xml",
                     "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                     "<manifest xmlns:android=\"http://schemas.android.com/apk/res/android\">\n" +
                         perm +
                         "  <application\n"
                         "      android:label=\"" +
                         opts.name +
                         "\"\n"
                         "      android:theme=\"@style/RefletTheme\">\n"
                         "    <activity\n"
                         "        android:name=\".MainActivity\"\n"
                         "        android:exported=\"true\"\n"
                         "        android:configChanges=\"orientation|screenSize|keyboardHidden\">\n"
                         "      <intent-filter>\n"
                         "        <action android:name=\"android.intent.action.MAIN\" />\n"
                         "        <category android:name=\"android.intent.category.LAUNCHER\" />\n"
                         "      </intent-filter>\n"
                         "    </activity>\n"
                         "  </application>\n"
                         "</manifest>\n",
                     created, err_out)) {
        return false;
      }

      if (!writeFile(project_dir, "android/app/src/main/res/values/styles.xml",
                     "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                     "<resources>\n"
                     "  <style name=\"RefletTheme\" parent=\"android:Theme.Material.NoActionBar\">\n"
                     "    <item name=\"android:windowFullscreen\">false</item>\n"
                     "  </style>\n"
                     "</resources>\n",
                     created, err_out)) {
        return false;
      }

      if (!writeFile(project_dir, "android/app/src/main/java/" + pkg_path + "/MainActivity.kt",
                     "package " + pkg +
                         "\n\n"
                         "import android.app.Activity\n"
                         "import android.content.Intent\n"
                         "import android.os.Bundle\n"
                         "import android.view.Surface\n"
                         "import android.view.SurfaceHolder\n"
                         "import android.view.SurfaceView\n\n"
                         "class MainActivity : Activity(), SurfaceHolder.Callback {\n"
                         "  companion object {\n"
                         "    init {\n"
                         "      System.loadLibrary(\"" +
                         lib_name +
                         "\")\n"
                         "    }\n"
                         "  }\n\n"
                         "  private external fun nativeOnSurfaceCreated(surface: Surface, width: Int, height: Int)\n"
                         "  private external fun nativeOnSurfaceChanged(width: Int, height: Int)\n"
                         "  private external fun nativeOnSurfaceDestroyed()\n\n"
                         "  override fun onCreate(savedInstanceState: Bundle?) {\n"
                         "    super.onCreate(savedInstanceState)\n"
                         "    val surfaceView = SurfaceView(this)\n"
                         "    surfaceView.holder.addCallback(this)\n"
                         "    setContentView(surfaceView)\n"
                         "  }\n\n"
                         "  override fun surfaceCreated(holder: SurfaceHolder) {\n"
                         "    val f = holder.surfaceFrame\n"
                         "    nativeOnSurfaceCreated(holder.surface, f.width(), f.height())\n"
                         "  }\n\n"
                         "  override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) "
                         "{\n"
                         "    nativeOnSurfaceChanged(width, height)\n"
                         "  }\n\n"
                         "  override fun surfaceDestroyed(holder: SurfaceHolder) {\n"
                         "    nativeOnSurfaceDestroyed()\n"
                         "  }\n\n"
                         "  fun restartApp() {\n"
                         "    val intent = packageManager.getLaunchIntentForPackage(packageName) ?: return\n"
                         "    intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TASK)\n"
                         "    startActivity(intent)\n"
                         "    Runtime.getRuntime().exit(0)\n"
                         "  }\n"
                         "}\n",
                     created, err_out)) {
        return false;
      }

      if (!writeFile(project_dir, "src/android_bridge.cpp",
                     "#if defined(__ANDROID__)\n"
                     "#include <android/native_window_jni.h>\n"
                     "#include <jni.h>\n"
                     "#include <reflet_windowing/platforms/android/android_activity.h>\n\n"
                     "namespace {\n"
                     "  ANativeWindow* g_window = nullptr;\n"
                     "}  // namespace\n\n"
                     "extern \"C\" JNIEXPORT void JNICALL\n"
                     "Java_" +
                         jni_pkg +
                         "_MainActivity_nativeOnSurfaceCreated(JNIEnv* env, jobject, jobject surface, jint width, jint "
                         "height) {\n"
                         "  if (g_window != nullptr) {\n"
                         "    ANativeWindow_release(g_window);\n"
                         "  }\n"
                         "  g_window = ANativeWindow_fromSurface(env, surface);\n"
                         "  static_cast<void>(width);\n"
                         "  static_cast<void>(height);\n"
                         "}\n\n"
                         "extern \"C\" JNIEXPORT void JNICALL\n"
                         "Java_" +
                         jni_pkg +
                         "_MainActivity_nativeOnSurfaceChanged(JNIEnv*, jobject, jint width, jint height) {\n"
                         "  static_cast<void>(width);\n"
                         "  static_cast<void>(height);\n"
                         "}\n\n"
                         "extern \"C\" JNIEXPORT void JNICALL\n"
                         "Java_" +
                         jni_pkg +
                         "_MainActivity_nativeOnSurfaceDestroyed(JNIEnv*, jobject) {\n"
                         "  if (g_window != nullptr) {\n"
                         "    ANativeWindow_release(g_window);\n"
                         "    g_window = nullptr;\n"
                         "  }\n"
                         "}\n"
                         "#endif\n",
                     created, err_out)) {
        return false;
      }
      return true;
    }

    bool scaffoldMacos(const fs::path& project_dir,
                       const PlatformScaffoldOptions& opts,
                       std::vector<std::string>& created,
                       std::string& err_out) {
      const std::string slug = projectSlug(opts.name);
      return writeFile(project_dir, "macos/Info.plist",
                       "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                       "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
                       "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                       "<plist version=\"1.0\">\n"
                       "<dict>\n"
                       "  <key>CFBundleName</key>\n"
                       "  <string>" +
                           opts.name +
                           "</string>\n"
                           "  <key>CFBundleIdentifier</key>\n"
                           "  <string>" +
                           opts.org + "." + slug +
                           "</string>\n"
                           "  <key>CFBundleVersion</key>\n"
                           "  <string>0.1.0</string>\n"
                           "  <key>CFBundleShortVersionString</key>\n"
                           "  <string>0.1.0</string>\n"
                           "  <key>CFBundlePackageType</key>\n"
                           "  <string>APPL</string>\n"
                           "  <key>NSHighResolutionCapable</key>\n"
                           "  <true/>\n"
                           "</dict>\n"
                           "</plist>\n",
                       created, err_out);
    }

    bool scaffoldWindows(const fs::path& project_dir,
                         const PlatformScaffoldOptions& opts,
                         std::vector<std::string>& created,
                         std::string& err_out) {
      static_cast<void>(opts);
      const bool ok1 = writeFile(project_dir, "windows/app.manifest",
                                 "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                                 "<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\">\n"
                                 "  <application xmlns=\"urn:schemas-microsoft-com:asm.v3\">\n"
                                 "    <windowsSettings>\n"
                                 "      <dpiAwareness "
                                 "xmlns=\"http://schemas.microsoft.com/SMI/2016/WindowsSettings\">PerMonitorV2</"
                                 "dpiAwareness>\n"
                                 "      <activeCodePage "
                                 "xmlns=\"http://schemas.microsoft.com/SMI/2019/WindowsSettings\">UTF-8</"
                                 "activeCodePage>\n"
                                 "    </windowsSettings>\n"
                                 "  </application>\n"
                                 "</assembly>\n",
                                 created, err_out);
      if (!ok1) {
        return false;
      }
      return writeFile(project_dir, "windows/app.rc",
                       "#include <windows.h>\n"
                       "1 RT_MANIFEST \"app.manifest\"\n",
                       created, err_out);
    }

    bool scaffoldLinux(const fs::path& project_dir,
                       const PlatformScaffoldOptions& opts,
                       std::vector<std::string>& created,
                       std::string& err_out) {
      const std::string slug = projectSlug(opts.name);
      return writeFile(project_dir, "linux/" + slug + ".desktop",
                       "[Desktop Entry]\n"
                       "Type=Application\n"
                       "Name=" +
                           opts.name +
                           "\n"
                           "Exec=" +
                           opts.name +
                           "\n"
                           "Terminal=false\n"
                           "Categories=Graphics;Utility;\n",
                       created, err_out);
    }

    bool scaffoldWeb(const fs::path& project_dir,
                     const PlatformScaffoldOptions& opts,
                     std::vector<std::string>& created,
                     std::string& err_out) {
      return writeFile(
          project_dir, "web/index.html",
          "<!doctype html>\n"
          "<html lang=\"en\">\n"
          "<head>\n"
          "  <meta charset=\"utf-8\" />\n"
          "  <meta name=\"viewport\" content=\"width=device-width,initial-scale=1\" />\n"
          "  <title>" +
              opts.name +
              "</title>\n"
              "  <style>html,body,canvas{margin:0;width:100%;height:100%;display:block;background:#0f172a;}"
              "</style>\n"
              "</head>\n"
              "<body>\n"
              "  <canvas id=\"canvas\"></canvas>\n"
              "  <script>\n"
              "    var Module = { canvas: document.getElementById('canvas') };\n"
              "  </script>\n"
              "  {{{ SCRIPT }}}\n"
              "</body>\n"
              "</html>\n",
          created, err_out);
    }

  }  // namespace

  std::string defaultHostPlatform() {
    const std::string_view os = hostOsName();
    if (os == "windows" || os == "macos" || os == "linux") {
      return std::string(os);
    }
    return "linux";
  }

  std::string projectSlug(std::string_view name) {
    std::string out;
    out.reserve(name.size());
    for (const unsigned char c : name) {
      if (std::isalnum(c)) {
        out.push_back(static_cast<char>(std::tolower(c)));
      } else {
        out.push_back('_');
      }
    }
    return out.empty() ? "app" : out;
  }

  bool parsePlatformList(std::string_view spec, std::vector<std::string>& out, std::string& err_out) {
    out.clear();
    auto pushUnique = [&](const std::string& p) {
      if (std::find(out.begin(), out.end(), p) == out.end()) {
        out.push_back(p);
      }
    };

    std::size_t pos = 0;
    while (pos <= spec.size()) {
      const std::size_t sep = spec.find_first_of(",;", pos);
      const std::size_t len = (sep == std::string_view::npos) ? (spec.size() - pos) : (sep - pos);
      const std::string tok = toLowerAscii(trimView(spec.substr(pos, len)));
      if (!tok.empty()) {
        if (tok == "all") {
          for (const char* p : {"linux", "windows", "macos", "android", "web"}) {
            pushUnique(p);
          }
        } else if (tok == "desktop") {
          for (const char* p : {"linux", "windows", "macos"}) {
            pushUnique(p);
          }
        } else if (tok == "mobile") {
          pushUnique("android");
        } else if (tok == "linux" || tok == "windows" || tok == "macos" || tok == "android" || tok == "web") {
          pushUnique(tok);
        } else {
          err_out =
              "Unknown platform '" + tok + "' (expected: linux, windows, macos, android, web, desktop, mobile, all).";
          return false;
        }
      }
      if (sep == std::string_view::npos) {
        break;
      }
      pos = sep + 1u;
    }

    if (out.empty()) {
      pushUnique(defaultHostPlatform());
    }
    return true;
  }

  std::string_view platformFolderName(std::string_view platform) noexcept {
    if (platform == "android" || platform == "macos" || platform == "windows" || platform == "linux" ||
        platform == "web") {
      return platform;
    }
    return {};
  }

  bool scaffoldPlatform(const fs::path& project_dir,
                        std::string_view platform,
                        const PlatformScaffoldOptions& opts,
                        std::vector<std::string>& created_files_out,
                        std::string& err_out) {
    if (platform == "android") {
      return scaffoldAndroid(project_dir, opts, created_files_out, err_out);
    }
    if (platform == "macos") {
      return scaffoldMacos(project_dir, opts, created_files_out, err_out);
    }
    if (platform == "windows") {
      return scaffoldWindows(project_dir, opts, created_files_out, err_out);
    }
    if (platform == "linux") {
      return scaffoldLinux(project_dir, opts, created_files_out, err_out);
    }
    if (platform == "web") {
      return scaffoldWeb(project_dir, opts, created_files_out, err_out);
    }
    err_out = "Unsupported platform: " + std::string(platform);
    return false;
  }

  bool removePlatformFiles(const fs::path& project_dir, std::string_view platform, std::string& err_out) {
    const std::string_view folder = platformFolderName(platform);
    if (folder.empty()) {
      err_out = "Unsupported platform: " + std::string(platform);
      return false;
    }
    std::error_code ec;
    fs::remove_all(project_dir / folder, ec);
    if (ec) {
      err_out = "Failed removing " + std::string(folder) + "/: " + ec.message();
      return false;
    }
    if (platform == "android") {
      fs::remove(project_dir / "src" / "android_bridge.cpp", ec);
    }
    return true;
  }

}  // namespace reflet::cli
