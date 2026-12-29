# Consumer R8/ProGuard rules for dev.reflet:reflet-android.
#
# Native code (reflet_platform/backends/android/android_host*.cpp) binds to RefletActivity through JNI:
#   * JNI_OnLoad -> FindClass("dev/reflet/runtime/RefletActivity") + RegisterNatives (the `native*` methods), and
#   * Core lifecycle upcall methods listed below.
# Optional platform upcall methods (clipboard, IME, notifications, shortcuts, haptics, file picker,
# accessibility, URL/share, PiP, multi-activity launch) are emitted as linker-GC'able REFLET_JNI_KEEP
# markers in the linked `.so` and kept automatically by reflet-jni-r8-sync.gradle.kts so unused bridges
# (NotificationsBridge, SystemServicesBridge, ImeBridge, ...) stay eligible for R8 shrinking.
#
# Keep the class name and the core lifecycle members above; do not widen this to dev.reflet.**.
-keep class dev.reflet.runtime.RefletActivity {
  # RegisterNatives targets (private external funs).
  native <methods>;

  # Core lifecycle upcalls looked up unconditionally from android_host.cpp.
  public void restartApp();
  public void setSystemBarsStyle(boolean, boolean);
  public void requestNextFrame();
  public void setPreferredFrameRate(float);
}
