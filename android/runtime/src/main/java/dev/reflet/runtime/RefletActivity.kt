package dev.reflet.runtime

import android.app.Activity
import android.content.Intent
import android.content.pm.PackageManager
import android.content.res.Configuration
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.view.Choreographer
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.Surface
import android.view.SurfaceHolder

/**
 * Base activity hosting a Reflet native application on a [SurfaceView][android.view.SurfaceView].
 *
 * Owns the activity lifecycle, the surface / Choreographer frame loop, touch and key input, and the `native*` JNI
 * entry points registered by the C++ host. Platform services live in the sibling bridges:
 * [ImeBridge], [InsetsBridge], [NotificationsBridge] and [SystemServicesBridge]. The public non-lifecycle methods
 * below are looked up by name from native code, so their names and signatures are part of the JNI contract.
 */
open class RefletActivity : Activity(), SurfaceHolder.Callback2, Choreographer.FrameCallback {
  open val nativeLibraryName: String = "reflet_app"

  private var nativeHandle: Long = 0L
  private var surfaceView: RefletSurfaceView? = null
  private var surfaceReady: Boolean = false
  private var resumed: Boolean = false
  private var frameScheduled: Boolean = false
  private var density: Float = 1.0f
  private val mainLooper: Looper = Looper.getMainLooper()
  private val mainHandler: Handler = Handler(mainLooper)
  private val scheduleFrameRunnable: Runnable = Runnable { scheduleFrameOnMainThread() }

  private var _ime: ImeBridge? = null
  private val ime: ImeBridge
    get() = _ime ?: ImeBridge(this) { surfaceView }.also { _ime = it }

  private var _notifications: NotificationsBridge? = null
  private val notifications: NotificationsBridge
    get() = _notifications ?: NotificationsBridge(this, mainHandler).also { _notifications = it }

  private var _systemServices: SystemServicesBridge? = null
  private val systemServices: SystemServicesBridge
    get() = _systemServices ?: SystemServicesBridge(this) { surfaceView }.also { _systemServices = it }
  private val insets = InsetsBridge(
    this,
    density = { density },
    isReady = { nativeHandle != 0L },
    onInsets = { top, right, bottom, left -> nativeInsetsChanged(nativeHandle, top, right, bottom, left) },
    onImeInsets = { top, right, bottom, left -> nativeImeInsetsChanged(nativeHandle, top, right, bottom, left) }
  )

  // Reusable 10-element pointer buffers to avoid per-touch allocations on the hot path.
  private val touchIds = IntArray(10)
  private val touchXs = FloatArray(10)
  private val touchYs = FloatArray(10)
  private val touchPressures = FloatArray(10)
  private var lastHistoricalTimeNs: Long = -1L
  private var lastHistoricalTimeMs: Long = -1L
  private var lastCurrentTimeNs: Long = -1L
  private var lastCurrentTimeMs: Long = -1L
  private var lastHistPosX: Float = 0f
  private var lastHistPosY: Float = 0f
  private var prevHistPosX: Float = 0f
  private var prevHistPosY: Float = 0f
  private var histSampleCount: Int = 0

  private external fun nativeCreate(
    density: Float,
    apiLevel: Int,
    filesDir: String,
    cacheDir: String,
    darkMode: Boolean,
    accentArgb: Int,
    dynamicColorSupported: Boolean,
    savedState: String
  ): Long
  private external fun nativeDestroy(handle: Long)
  private external fun nativeSurfaceCreated(handle: Long, surface: Surface, width: Int, height: Int, density: Float)
  private external fun nativeSurfaceChanged(handle: Long, width: Int, height: Int, density: Float)
  private external fun nativeSurfaceDestroyed(handle: Long)
  private external fun nativeRenderFrame(handle: Long, frameTimeNanos: Long): Boolean
  private external fun nativeRedrawNeeded(handle: Long)
  private external fun nativePause(handle: Long)
  private external fun nativeResume(handle: Long)
  private external fun nativeInsetsChanged(handle: Long, topDp: Float, rightDp: Float, bottomDp: Float, leftDp: Float)
  private external fun nativeImeInsetsChanged(handle: Long, topDp: Float, rightDp: Float, bottomDp: Float, leftDp: Float)
  private external fun nativeTouch(
    handle: Long,
    action: Int,
    ids: IntArray,
    xs: FloatArray,
    ys: FloatArray,
    pressures: FloatArray,
    count: Int,
    eventTimeNs: Long,
    isHistorical: Boolean
  ): Boolean
  private external fun nativeKey(handle: Long, action: Int, keyCode: Int, unicodeChar: Int, metaState: Int): Boolean
  private external fun nativeImeEvent(
    handle: Long,
    eventType: Int,
    text: String,
    cursorStart: Int,
    cursorEnd: Int
  ): Boolean
  private external fun nativeImeEventEx(
    handle: Long,
    eventType: Int,
    text: String,
    cursorStart: Int,
    cursorEnd: Int,
    deleteBefore: Int,
    deleteAfter: Int,
    actionCode: Int
  ): Boolean
  private external fun nativeThemeChanged(handle: Long, darkMode: Boolean, accentArgb: Int, dynamicSupported: Boolean)
  private external fun nativeThemePaletteChanged(
    handle: Long,
    darkMode: Boolean,
    palette5: IntArray,
    dynamicSupported: Boolean
  )
  private external fun nativeAccessibilityPreferencesChanged(
    handle: Long,
    fontScale: Float,
    contrast: Float,
    reducedMotion: Boolean,
    reducedBlur: Boolean,
    screenReaderActive: Boolean,
    posture: Int
  )
  private external fun nativeTrimMemory(handle: Long, level: Int)
  private external fun nativeBackPressed(handle: Long): Boolean
  private external fun nativeBackProgress(handle: Long, progress: Float, touchXDp: Float, touchYDp: Float, swipeEdge: Int)
  private external fun nativeBackCancelled(handle: Long)
  private external fun nativeSaveState(handle: Long): String
  private external fun nativeDeepLink(handle: Long, uri: String)
  private external fun nativePermissionResult(handle: Long, permission: String, granted: Boolean)
  private external fun nativeFilePicked(handle: Long, uri: String)
  private external fun nativeSetRoute(handle: Long, route: String, shortcutId: String)
  private external fun nativeOnPipChanged(handle: Long, inPip: Boolean)
  private external fun nativeOnNotificationAction(
    handle: Long,
    id: Int,
    actionId: String,
    payload: String,
    replyText: String,
    dismissed: Boolean
  )
  private external fun nativeOnShortcut(handle: Long, shortcutId: String, route: String)

  private fun pushThemeAndPreferences(config: Configuration = resources.configuration) {
    if (nativeHandle == 0L) {
      return
    }
    val dark = insets.isNightMode(config)
    val dynamicSupported = insets.isDynamicColorSupported()
    val palette = insets.resolveDynamicPalette()
    nativeThemePaletteChanged(nativeHandle, dark, palette, dynamicSupported)
    nativeAccessibilityPreferencesChanged(
      nativeHandle,
      config.fontScale.takeIf { it > 0f } ?: 1.0f,
      insets.resolveContrast(),
      insets.resolveReducedMotion(),
      insets.resolveReducedBlur(),
      insets.isScreenReaderActive(),
      insets.resolvePostureHint(config)
    )
  }

  private fun dispatchNotificationIntent(intent: Intent?) {
    if (nativeHandle == 0L || intent == null || !intent.hasExtra(EXTRA_NOTIF_ID)) {
      return
    }
    val action = notifications.readAction(intent) ?: return
    nativeOnNotificationAction(nativeHandle, action.id, action.actionId, action.payload, action.replyText, action.dismissed)
  }

  private fun dispatchShortcutIntent(intent: Intent?) {
    if (intent == null || nativeHandle == 0L) {
      return
    }
    val shortcutId = systemServices.readShortcutId(intent)
    if (shortcutId.isEmpty()) {
      return
    }
    nativeOnShortcut(nativeHandle, shortcutId, systemServices.readRoute(intent))
  }

  private fun dispatchDeepLink(intent: Intent?) {
    val data = systemServices.readDeepLink(intent) ?: return
    if (nativeHandle != 0L) {
      nativeDeepLink(nativeHandle, data)
    }
  }

  override fun onCreate(savedInstanceState: Bundle?) {
    super.onCreate(savedInstanceState)
    System.loadLibrary(nativeLibraryName)
    density = resources.displayMetrics.density.takeIf { it > 0f } ?: 1.0f
    val savedState = savedInstanceState?.getString(STATE_BUNDLE_KEY) ?: ""
    nativeHandle = nativeCreate(
      density,
      Build.VERSION.SDK_INT,
      filesDir.absolutePath,
      cacheDir.absolutePath,
      insets.isNightMode(),
      insets.resolveAccentArgb(),
      insets.isDynamicColorSupported(),
      savedState
    )

    if (nativeHandle != 0L) {
      pushThemeAndPreferences(resources.configuration)
      nativeSetRoute(nativeHandle, systemServices.readRoute(intent), systemServices.readShortcutId(intent))
      dispatchNotificationIntent(intent)
      dispatchShortcutIntent(intent)
    }

    insets.configureEdgeToEdge()

    val view = RefletSurfaceView(
      this,
      onImeEventEx = { type, text, start, end, delBefore, delAfter, actionCode ->
        if (nativeHandle != 0L) {
          nativeImeEventEx(nativeHandle, type, text, start, end, delBefore, delAfter, actionCode)
        } else {
          false
        }
      },
      onDispatchKey = { keyEvent -> dispatchKeyEvent(keyEvent) }
    )
    surfaceView = view
    view.holder.addCallback(this)
    insets.install(view)
    setContentView(view)

    insets.registerAccessibilityListeners { pushThemeAndPreferences(resources.configuration) }
    dispatchDeepLink(intent)
    registerPredictiveBack()
  }

  private fun registerPredictiveBack() {
    systemServices.registerPredictiveBack(
      density = { density },
      isReady = { nativeHandle != 0L },
      onProgress = { progress, touchXDp, touchYDp, swipeEdge ->
        nativeBackProgress(nativeHandle, progress, touchXDp, touchYDp, swipeEdge)
      },
      onCancelled = { nativeBackCancelled(nativeHandle) },
      onInvoked = {
        if (nativeHandle == 0L || !nativeBackPressed(nativeHandle)) {
          finish()
        }
      }
    )
  }

  override fun onNewIntent(intent: Intent?) {
    super.onNewIntent(intent)
    setIntent(intent)
    dispatchNotificationIntent(intent)
    dispatchShortcutIntent(intent)
    dispatchDeepLink(intent)
  }

  override fun onRequestPermissionsResult(
    requestCode: Int,
    permissions: Array<out String>,
    grantResults: IntArray
  ) {
    super.onRequestPermissionsResult(requestCode, permissions, grantResults)
    if (nativeHandle == 0L) {
      return
    }
    val count = permissions.size.coerceAtMost(grantResults.size)
    for (i in 0 until count) {
      nativePermissionResult(nativeHandle, permissions[i], grantResults[i] == PackageManager.PERMISSION_GRANTED)
    }
  }

  @Suppress("DEPRECATION")
  override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
    super.onActivityResult(requestCode, resultCode, data)
    if (requestCode == SystemServicesBridge.REQ_FILE_PICKER && nativeHandle != 0L) {
      val uriStr = if (resultCode == RESULT_OK) (data?.dataString ?: "") else ""
      nativeFilePicked(nativeHandle, uriStr)
    }
  }

  override fun onConfigurationChanged(newConfig: Configuration) {
    super.onConfigurationChanged(newConfig)
    density = resources.displayMetrics.density.takeIf { it > 0f } ?: density
    pushThemeAndPreferences(newConfig)
  }

  override fun onPictureInPictureModeChanged(isInPictureInPictureMode: Boolean, newConfig: Configuration) {
    super.onPictureInPictureModeChanged(isInPictureInPictureMode, newConfig)
    if (nativeHandle != 0L) {
      nativeOnPipChanged(nativeHandle, isInPictureInPictureMode)
    }
  }

  override fun onTrimMemory(level: Int) {
    super.onTrimMemory(level)
    if (nativeHandle != 0L) {
      nativeTrimMemory(nativeHandle, level)
    }
  }

  @Suppress("DEPRECATION")
  override fun onLowMemory() {
    super.onLowMemory()
    if (nativeHandle != 0L) {
      nativeTrimMemory(nativeHandle, 15)
    }
  }

  override fun onSaveInstanceState(outState: Bundle) {
    if (nativeHandle != 0L) {
      val encoded = nativeSaveState(nativeHandle)
      if (encoded.isNotEmpty()) {
        outState.putString(STATE_BUNDLE_KEY, encoded)
      }
    }
    super.onSaveInstanceState(outState)
  }

  @Suppress("DEPRECATION", "OVERRIDE_DEPRECATION")
  override fun onBackPressed() {
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
      super.onBackPressed()
      return
    }
    if (nativeHandle != 0L && nativeBackPressed(nativeHandle)) {
      return
    }
    super.onBackPressed()
  }

  override fun onResume() {
    super.onResume()
    resumed = true
    if (nativeHandle != 0L) {
      nativeResume(nativeHandle)
    }
    if (surfaceReady && !frameScheduled) {
      frameScheduled = true
      Choreographer.getInstance().postFrameCallback(this)
    }
  }

  override fun onPause() {
    resumed = false
    frameScheduled = false
    Choreographer.getInstance().removeFrameCallback(this)
    if (nativeHandle != 0L) {
      nativePause(nativeHandle)
    }
    super.onPause()
  }
  override fun onDestroy() {
    insets.unregisterAccessibilityListeners()
    _systemServices?.unregisterPredictiveBack()
    frameScheduled = false
    Choreographer.getInstance().removeFrameCallback(this)
    if (nativeHandle != 0L) {
      nativeDestroy(nativeHandle)
      nativeHandle = 0L
    }
    surfaceView = null
    super.onDestroy()
  }

  override fun surfaceCreated(holder: SurfaceHolder) {
    surfaceReady = true
    val f = holder.surfaceFrame
    if (nativeHandle != 0L) {
      nativeSurfaceCreated(nativeHandle, holder.surface, f.width(), f.height(), density)
    }
    if (resumed) {
      Choreographer.getInstance().removeFrameCallback(this)
      frameScheduled = true
      Choreographer.getInstance().postFrameCallback(this)
    }
  }

  override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
    if (nativeHandle != 0L) {
      nativeSurfaceChanged(nativeHandle, width, height, density)
    }
  }

  override fun surfaceRedrawNeeded(holder: SurfaceHolder) {
    if (surfaceReady && nativeHandle != 0L) {
      nativeRedrawNeeded(nativeHandle)
    }
  }

  override fun surfaceDestroyed(holder: SurfaceHolder) {
    surfaceReady = false
    frameScheduled = false
    Choreographer.getInstance().removeFrameCallback(this)
    if (nativeHandle != 0L) {
      nativeSurfaceDestroyed(nativeHandle)
    }
  }

  override fun doFrame(frameTimeNanos: Long) {
    frameScheduled = false
    if (!resumed || !surfaceReady || nativeHandle == 0L) {
      return
    }
    val keepAnimating = nativeRenderFrame(nativeHandle, frameTimeNanos)
    if (keepAnimating && resumed && surfaceReady && !frameScheduled) {
      frameScheduled = true
      Choreographer.getInstance().postFrameCallback(this)
    }
  }

  private fun scheduleFrameOnMainThread() {
    if (resumed && surfaceReady && nativeHandle != 0L && !frameScheduled) {
      frameScheduled = true
      Choreographer.getInstance().postFrameCallback(this)
    }
  }

  fun requestNextFrame() {
    if (Looper.myLooper() === mainLooper) {
      scheduleFrameOnMainThread()
    } else {
      mainHandler.post(scheduleFrameRunnable)
    }
  }

  fun setPreferredFrameRate(hz: Float) {
    val apply = Runnable {
      if (!surfaceReady) {
        return@Runnable
      }
      val surface = surfaceView?.holder?.surface ?: return@Runnable
      if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
        surface.setFrameRate(
          hz,
          Surface.FRAME_RATE_COMPATIBILITY_DEFAULT,
          Surface.CHANGE_FRAME_RATE_ONLY_IF_SEAMLESS
        )
      } else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
        surface.setFrameRate(hz, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT)
      }
    }
    if (Looper.myLooper() === mainLooper) {
      apply.run()
    } else {
      mainHandler.post(apply)
    }
  }

  open fun configurePipParams(
    autoEnter: Boolean = systemServices.pipAutoEnterEnabled,
    aspectWidth: Int = 16,
    aspectHeight: Int = 9,
    seamlessResize: Boolean = true
  ) {
    systemServices.configurePipParams(autoEnter, aspectWidth, aspectHeight, seamlessResize)
  }

  override fun onUserLeaveHint() {
    super.onUserLeaveHint()
    if (_systemServices?.pipAutoEnterEnabled == true &&
      Build.VERSION.SDK_INT in Build.VERSION_CODES.O until Build.VERSION_CODES.S
    ) {
      enterPipMode()
    }
  }

  override fun onTouchEvent(event: MotionEvent): Boolean {
    if (nativeHandle == 0L) {
      return super.onTouchEvent(event)
    }
    val count = event.pointerCount.coerceAtMost(10)
    if (count <= 0) {
      return false
    }
    val actionMasked = event.actionMasked
    if ((actionMasked == MotionEvent.ACTION_POINTER_DOWN || actionMasked == MotionEvent.ACTION_POINTER_UP) &&
      event.actionIndex >= count
    ) {
      return true
    }
    if (actionMasked == MotionEvent.ACTION_DOWN) {
      lastHistoricalTimeNs = -1L
      lastHistoricalTimeMs = -1L
      lastCurrentTimeNs = -1L
      lastCurrentTimeMs = -1L
      histSampleCount = 0
    }
    val ids = touchIds
    val xs = touchXs
    val ys = touchYs
    val pressures = touchPressures
    val useNanos = Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE
    val currentMs = event.eventTime
    val currentNs = if (useNanos) event.eventTimeNanos else (currentMs * 1_000_000L)
    var handled = false
    if (actionMasked == MotionEvent.ACTION_MOVE && event.historySize > 0) {
      for (h in 0 until event.historySize) {
        val sampleNs: Long
        if (useNanos) {
          val histNs = event.getHistoricalEventTimeNanos(h)
          if (histNs <= lastHistoricalTimeNs || histNs > currentNs) {
            continue
          }
          lastHistoricalTimeNs = histNs
          sampleNs = histNs
        } else {
          val histMs = event.getHistoricalEventTime(h)
          if (histMs < lastHistoricalTimeMs || histMs > currentMs) {
            continue
          }
          lastHistoricalTimeMs = histMs
          sampleNs = histMs * 1_000_000L
        }
        for (i in 0 until count) {
          ids[i] = event.getPointerId(i)
          xs[i] = event.getHistoricalX(i, h)
          ys[i] = event.getHistoricalY(i, h)
          pressures[i] = event.getHistoricalPressure(i, h)
        }
        if (count > 0) {
          prevHistPosX = lastHistPosX
          prevHistPosY = lastHistPosY
          lastHistPosX = xs[0]
          lastHistPosY = ys[0]
          histSampleCount++
        }
        handled = nativeTouch(nativeHandle, event.action, ids, xs, ys, pressures, count, sampleNs, true) || handled
      }
    }
    val skipResampledCurrent =
      actionMasked == MotionEvent.ACTION_MOVE &&
        event.historySize > 0 &&
        if (useNanos) {
          val dtNs = currentNs - lastHistoricalTimeNs
          currentNs < lastHistoricalTimeNs ||
            (dtNs < 1_500_000L && histSampleCount >= 2 &&
              ((lastHistPosX - prevHistPosX) * (event.getX(0) - lastHistPosX) < 0f ||
                (lastHistPosY - prevHistPosY) * (event.getY(0) - lastHistPosY) < 0f))
        } else {
          currentMs < lastHistoricalTimeMs
        }
    if (useNanos) {
      if (currentNs > lastCurrentTimeNs) {
        lastCurrentTimeNs = currentNs
      }
    } else if (currentMs > lastCurrentTimeMs) {
      lastCurrentTimeMs = currentMs
    }
    if (!skipResampledCurrent) {
      for (i in 0 until count) {
        ids[i] = event.getPointerId(i)
        xs[i] = event.getX(i)
        ys[i] = event.getY(i)
        pressures[i] = event.getPressure(i)
      }
      handled = nativeTouch(nativeHandle, event.action, ids, xs, ys, pressures, count, currentNs, false) || handled
    }
    return handled || super.onTouchEvent(event)
  }

  override fun dispatchKeyEvent(event: KeyEvent): Boolean {
    if (nativeHandle != 0L) {
      val unicode = if (event.action == KeyEvent.ACTION_DOWN) event.unicodeChar else 0
      if (nativeKey(nativeHandle, event.action, event.keyCode, unicode, event.metaState)) {
        return true
      }
    }
    return super.dispatchKeyEvent(event)
  }


  fun setSystemBarsStyle(lightStatusBar: Boolean, lightNavBar: Boolean) =
    insets.setSystemBarsStyle(lightStatusBar, lightNavBar)

  fun announceAccessibility(text: String, assertive: Boolean): Boolean =
    insets.announceAccessibility(surfaceView, text, assertive)

  fun isScreenReaderActive(): Boolean = insets.isScreenReaderActive()

  fun requestNotificationPermission(): Boolean =
    notifications.requestNotificationPermission()

  fun createNotificationChannel(
    id: String,
    name: String,
    description: String,
    urgency: Int,
    enableLights: Boolean,
    enableVibration: Boolean,
    showBadge: Boolean
  ): Boolean =
    notifications.createNotificationChannel(id, name, description, urgency, enableLights, enableVibration, showBadge)

  fun deleteNotificationChannel(id: String): Boolean =
    notifications.deleteNotificationChannel(id)

  fun cancelAllNotifications(): Boolean =
    notifications.cancelAllNotifications()

  fun showNotificationLive(
    id: Int,
    title: String,
    body: String,
    channelId: String,
    subText: String,
    bigText: String,
    imagePath: String,
    groupKey: String,
    payload: String,
    urgency: Int,
    style: Int,
    progress: Int,
    maxProgress: Int,
    indeterminate: Boolean,
    onlyAlertOnce: Boolean,
    ongoing: Boolean,
    silent: Boolean,
    autoCancel: Boolean,
    isGroupSummary: Boolean,
    badgeCount: Int,
    scheduleDelayMs: Long,
    actionIds: Array<String>,
    actionLabels: Array<String>,
    actionInlineReply: BooleanArray,
    actionPlaceholders: Array<String>,
    shortCriticalText: String,
    requestPromotedOngoing: Boolean
  ): Boolean =
    notifications.showNotificationLive(id, title, body, channelId, subText, bigText, imagePath, groupKey, payload, urgency, style, progress, maxProgress, indeterminate, onlyAlertOnce, ongoing, silent, autoCancel, isGroupSummary, badgeCount, scheduleDelayMs, actionIds, actionLabels, actionInlineReply, actionPlaceholders, shortCriticalText, requestPromotedOngoing)

  fun showNotificationRich(
    id: Int,
    title: String,
    body: String,
    channelId: String,
    subText: String,
    bigText: String,
    imagePath: String,
    groupKey: String,
    payload: String,
    urgency: Int,
    style: Int,
    progress: Int,
    maxProgress: Int,
    indeterminate: Boolean,
    onlyAlertOnce: Boolean,
    ongoing: Boolean,
    silent: Boolean,
    autoCancel: Boolean,
    isGroupSummary: Boolean,
    badgeCount: Int,
    scheduleDelayMs: Long,
    actionIds: Array<String>,
    actionLabels: Array<String>,
    actionInlineReply: BooleanArray,
    actionPlaceholders: Array<String>
  ): Boolean =
    notifications.showNotificationRich(id, title, body, channelId, subText, bigText, imagePath, groupKey, payload, urgency, style, progress, maxProgress, indeterminate, onlyAlertOnce, ongoing, silent, autoCancel, isGroupSummary, badgeCount, scheduleDelayMs, actionIds, actionLabels, actionInlineReply, actionPlaceholders)

  fun showNotification(id: Int, title: String, body: String, channelId: String, urgency: Int): Boolean =
    notifications.showNotification(id, title, body, channelId, urgency)

  fun cancelNotification(id: Int): Boolean =
    notifications.cancelNotification(id)

  fun triggerHaptic(style: Int): Boolean =
    systemServices.triggerHaptic(style)

  fun openUrl(url: String): Boolean =
    systemServices.openUrl(url)

  fun shareText(title: String, text: String): Boolean =
    systemServices.shareText(title, text)

  fun openFilePicker(mime: String, save: Boolean): Boolean =
    systemServices.openFilePicker(mime, save)

  fun setDynamicShortcuts(
    ids: Array<String>,
    shortLabels: Array<String>,
    longLabels: Array<String>,
    routes: Array<String>
  ): Boolean =
    systemServices.setDynamicShortcuts(ids, shortLabels, longLabels, routes)

  fun pushDynamicShortcut(id: String, shortLabel: String, longLabel: String, route: String): Boolean =
    systemServices.pushDynamicShortcut(id, shortLabel, longLabel, route)

  fun removeDynamicShortcuts(ids: Array<String>): Boolean =
    systemServices.removeDynamicShortcuts(ids)

  fun removeAllDynamicShortcuts(): Boolean =
    systemServices.removeAllDynamicShortcuts()

  fun requestPinShortcut(id: String, shortLabel: String, longLabel: String, route: String): Boolean =
    systemServices.requestPinShortcut(id, shortLabel, longLabel, route)

  fun getClipboardText(): String =
    systemServices.getClipboardText()

  fun setClipboardText(text: String) =
    systemServices.setClipboardText(text)

  fun restartApp() =
    systemServices.restartApp()

  fun launchActivity(route: String): Boolean =
    systemServices.launchActivity(route)

  fun enterPipMode(): Boolean =
    systemServices.enterPipMode()

  fun setImeEnabled(enabled: Boolean) =
    ime.setImeEnabled(enabled)

  fun setImeInputConfig(inputType: Int, capitalization: Int, action: Int, flags: Int) =
    ime.setImeInputConfig(inputType, capitalization, action, flags)

  fun setImeTextState(
    text: String,
    selStartBytes: Int,
    selEndBytes: Int,
    compStartBytes: Int,
    compEndBytes: Int
  ) =
    ime.setImeTextState(text, selStartBytes, selEndBytes, compStartBytes, compEndBytes)

  companion object {
    private const val STATE_BUNDLE_KEY = "reflet_app_state"
    private const val EXTRA_NOTIF_ID = "dev.reflet.extra.NOTIF_ID"
  }
}
