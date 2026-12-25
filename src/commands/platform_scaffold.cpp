#include "commands/platform_scaffold.h"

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

    bool scaffoldAndroid(const fs::path& project_dir,
                         const PlatformScaffoldOptions& opts,
                         std::vector<std::string>& created,
                         std::string& err_out) {
      const std::string slug = sanitizePkgSegment(opts.name);
      const std::string pkg = opts.org + "." + slug;
      const std::string pkg_path = orgToPath(pkg);
      const std::string jni_pkg = orgToJniPrefix(pkg);
      const std::string lib_name = projectSlug(opts.name);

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

      if (!writeFile(project_dir, "android/build.gradle.kts",
                     "plugins {\n"
                     "  id(\"com.android.application\") version \"8.7.0\" apply false\n"
                     "  id(\"org.jetbrains.kotlin.android\") version \"2.0.21\" apply false\n"
                     "}\n",
                     created, err_out)) {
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

      if (!writeFile(project_dir, "android/app/build.gradle.kts",
                     "plugins {\n"
                     "  id(\"com.android.application\")\n"
                     "  id(\"org.jetbrains.kotlin.android\")\n"
                     "}\n\n"
                     "android {\n"
                     "  namespace = \"" +
                         pkg +
                         "\"\n"
                         "  compileSdk = 35\n\n"
                         "  defaultConfig {\n"
                         "    applicationId = \"" +
                         pkg +
                         "\"\n"
                         "    minSdk = 24\n"
                         "    targetSdk = 35\n"
                         "    versionCode = 1\n"
                         "    versionName = \"0.1.0\"\n"
                         "    ndk {\n"
                         "      abiFilters += listOf(\"arm64-v8a\", \"armeabi-v7a\")\n"
                         "    }\n"
                         "    externalNativeBuild {\n"
                         "      cmake {\n"
                         "        arguments += listOf(\"-DANDROID_STL=c++_shared\")\n"
                         "      }\n"
                         "    }\n"
                         "  }\n\n"
                         "  externalNativeBuild {\n"
                         "    cmake {\n"
                         "      path = file(\"../../CMakeLists.txt\")\n"
                         "      version = \"3.28.1\"\n"
                         "    }\n"
                         "  }\n\n"
                         "  compileOptions {\n"
                         "    sourceCompatibility = JavaVersion.VERSION_17\n"
                         "    targetCompatibility = JavaVersion.VERSION_17\n"
                         "  }\n"
                         "  kotlinOptions {\n"
                         "    jvmTarget = \"17\"\n"
                         "  }\n"
                         "}\n",
                     created, err_out)) {
        return false;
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
                     "#include <reflet_windowing/platforms/android/activity.h>\n\n"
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
