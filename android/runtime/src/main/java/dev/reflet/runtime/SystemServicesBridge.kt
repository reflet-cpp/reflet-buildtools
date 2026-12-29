package dev.reflet.runtime

import android.app.Activity
import android.app.PictureInPictureParams
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.content.pm.ShortcutInfo
import android.content.pm.ShortcutManager
import android.net.Uri
import android.os.Build
import android.os.Looper
import android.os.VibrationEffect
import android.os.Vibrator
import android.os.VibratorManager
import android.util.Rational
import android.view.HapticFeedbackConstants
import android.view.View
import android.window.BackEvent
import android.window.OnBackAnimationCallback
import android.window.OnBackInvokedCallback
import android.window.OnBackInvokedDispatcher

/**
 * Clipboard, haptics, intents (URL / share / file picker / deep links), dynamic shortcuts, picture-in-picture
 * and predictive-back registration.
 */
internal class SystemServicesBridge(
  private val activity: Activity,
  private val viewProvider: () -> View?
) {
  private val mainLooper: Looper = Looper.getMainLooper()
  private var backCallback: Any? = null

  /** Opt-in PiP configuration (API 31+ auto-enter & seamless resize). */
  var pipAutoEnterEnabled: Boolean = false
    private set
  private var pipAspectRatio: Rational? = null

  /** Returns the deep-link URI carried by [intent], or `null` when absent or empty. */
  fun readDeepLink(intent: Intent?): String? = intent?.dataString?.takeIf { it.isNotEmpty() }

  /** Returns the route carried by [intent] (empty when absent). */
  fun readRoute(intent: Intent?): String = intent?.getStringExtra(EXTRA_ROUTE) ?: ""

  /** Returns the shortcut id carried by [intent] (empty when absent). */
  fun readShortcutId(intent: Intent?): String = intent?.getStringExtra(EXTRA_SHORTCUT_ID) ?: ""

  /** Registers the predictive-back callback (API 33+; animated progress on API 34+). */
  fun registerPredictiveBack(
    density: () -> Float,
    isReady: () -> Boolean,
    onProgress: (progress: Float, touchXDp: Float, touchYDp: Float, swipeEdge: Int) -> Unit,
    onCancelled: () -> Unit,
    onInvoked: () -> Unit
  ) {
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
      val cb = object : OnBackAnimationCallback {
        override fun onBackStarted(backEvent: BackEvent) {
          if (isReady()) {
            val inv = 1.0f / density()
            onProgress(backEvent.progress, backEvent.touchX * inv, backEvent.touchY * inv, backEvent.swipeEdge)
          }
        }

        override fun onBackProgressed(backEvent: BackEvent) {
          if (isReady()) {
            val inv = 1.0f / density()
            onProgress(backEvent.progress, backEvent.touchX * inv, backEvent.touchY * inv, backEvent.swipeEdge)
          }
        }

        override fun onBackCancelled() {
          if (isReady()) {
            onCancelled()
          }
        }

        override fun onBackInvoked() {
          onInvoked()
        }
      }
      backCallback = cb
      activity.onBackInvokedDispatcher.registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT, cb)
    } else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
      val cb = OnBackInvokedCallback { onInvoked() }
      backCallback = cb
      activity.onBackInvokedDispatcher.registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT, cb)
    }
  }

  fun unregisterPredictiveBack() {
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
      val cb = backCallback as? OnBackInvokedCallback
      if (cb != null) {
        activity.onBackInvokedDispatcher.unregisterOnBackInvokedCallback(cb)
        backCallback = null
      }
    }
  }

  fun configurePipParams(autoEnter: Boolean, aspectWidth: Int, aspectHeight: Int, seamlessResize: Boolean) {
    pipAutoEnterEnabled = autoEnter
    if (aspectWidth > 0 && aspectHeight > 0) {
      pipAspectRatio = Rational(aspectWidth, aspectHeight)
    }
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
      try {
        val builder = PictureInPictureParams.Builder()
          .setAutoEnterEnabled(autoEnter)
          .setSeamlessResizeEnabled(seamlessResize)
        pipAspectRatio?.let { builder.setAspectRatio(it) }
        activity.setPictureInPictureParams(builder.build())
      } catch (_: Exception) {
      }
    }
  }

  fun launchActivity(route: String): Boolean {
    return try {
      val next = Intent(activity, activity::class.java).apply {
        putExtra(EXTRA_ROUTE, route)
        addFlags(Intent.FLAG_ACTIVITY_NEW_DOCUMENT or Intent.FLAG_ACTIVITY_MULTIPLE_TASK)
      }
      activity.startActivity(next)
      true
    } catch (_: Exception) {
      false
    }
  }

  fun enterPipMode(): Boolean {
    return if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
      try {
        val builder = PictureInPictureParams.Builder()
        pipAspectRatio?.let { builder.setAspectRatio(it) }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
          builder.setAutoEnterEnabled(pipAutoEnterEnabled)
          builder.setSeamlessResizeEnabled(true)
        }
        activity.enterPictureInPictureMode(builder.build())
      } catch (_: Exception) {
        false
      }
    } else {
      false
    }
  }

  fun triggerHaptic(style: Int): Boolean {
    return try {
      // Matches reflet::HapticStyle enum values:
      // 0=Light, 1=Medium, 2=Heavy, 3=Selection, 4=Success, 5=Warning, 6=Error,
      // 7=SegmentTick, 8=SegmentFrequentTick, 9=ToggleOn, 10=ToggleOff,
      // 11=Confirm, 12=Reject, 13=GestureStart, 14=GestureEnd, 15=LongPress,
      // 16=ClockTick, 17=SpringSnap
      val view = viewProvider()
      if (view != null && Looper.myLooper() === mainLooper) {
        val feedbackConst = when (style) {
          3, 16 -> HapticFeedbackConstants.CLOCK_TICK
          4, 11 -> resolveHapticConstant("CONFIRM", HapticFeedbackConstants.CONTEXT_CLICK)
          5, 6, 12 -> resolveHapticConstant("REJECT", HapticFeedbackConstants.LONG_PRESS)
          7 -> resolveHapticConstant("SEGMENT_TICK", HapticFeedbackConstants.CLOCK_TICK)
          8 -> resolveHapticConstant("SEGMENT_FREQUENT_TICK", HapticFeedbackConstants.CLOCK_TICK)
          9 -> resolveHapticConstant("TOGGLE_ON", HapticFeedbackConstants.VIRTUAL_KEY)
          10 -> resolveHapticConstant("TOGGLE_OFF", HapticFeedbackConstants.VIRTUAL_KEY)
          13 -> resolveHapticConstant("GESTURE_START", HapticFeedbackConstants.VIRTUAL_KEY)
          14 -> resolveHapticConstant("GESTURE_END", HapticFeedbackConstants.VIRTUAL_KEY)
          15 -> HapticFeedbackConstants.LONG_PRESS
          17 -> resolveHapticConstant("SEGMENT_TICK", HapticFeedbackConstants.CLOCK_TICK)
          else -> -1
        }
        if (feedbackConst >= 0 && view.performHapticFeedback(feedbackConst)) {
          return true
        }
      }

      val vibrator = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
        val vm = activity.getSystemService(Context.VIBRATOR_MANAGER_SERVICE) as? VibratorManager
        vm?.defaultVibrator
      } else {
        @Suppress("DEPRECATION")
        activity.getSystemService(Context.VIBRATOR_SERVICE) as? Vibrator
      } ?: return false

      if (style == 17 && Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
        if (vibrator.areAllPrimitivesSupported(
            VibrationEffect.Composition.PRIMITIVE_QUICK_RISE,
            VibrationEffect.Composition.PRIMITIVE_TICK
          )
        ) {
          val comp = VibrationEffect.startComposition()
            .addPrimitive(VibrationEffect.Composition.PRIMITIVE_QUICK_RISE, 0.5f)
            .addPrimitive(VibrationEffect.Composition.PRIMITIVE_TICK, 0.8f, 18)
            .compose()
          vibrator.vibrate(comp)
          return true
        }
      }

      if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
        val effect = when (style) {
          3, 7, 8, 16, 17 -> VibrationEffect.EFFECT_TICK
          2, 6, 12, 15 -> VibrationEffect.EFFECT_HEAVY_CLICK
          4, 5, 11 -> VibrationEffect.EFFECT_DOUBLE_CLICK
          else -> VibrationEffect.EFFECT_CLICK
        }
        vibrator.vibrate(VibrationEffect.createPredefined(effect))
      } else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
        val ms = when (style) {
          3, 7, 8, 16, 17 -> 10L
          2, 6, 12, 15 -> 40L
          else -> 20L
        }
        vibrator.vibrate(VibrationEffect.createOneShot(ms, VibrationEffect.DEFAULT_AMPLITUDE))
      } else {
        @Suppress("DEPRECATION")
        vibrator.vibrate(20L)
      }
      true
    } catch (_: Exception) {
      false
    }
  }

  fun openUrl(url: String): Boolean {
    return try {
      val intent = Intent(Intent.ACTION_VIEW, Uri.parse(url))
      intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
      activity.startActivity(intent)
      true
    } catch (_: Exception) {
      false
    }
  }

  fun shareText(title: String, text: String): Boolean {
    return try {
      val send = Intent(Intent.ACTION_SEND).apply {
        type = "text/plain"
        putExtra(Intent.EXTRA_SUBJECT, title)
        putExtra(Intent.EXTRA_TEXT, text)
      }
      activity.startActivity(Intent.createChooser(send, title))
      true
    } catch (_: Exception) {
      false
    }
  }

  @Suppress("DEPRECATION")
  fun openFilePicker(mime: String, save: Boolean): Boolean {
    return try {
      val intent = Intent(if (save) Intent.ACTION_CREATE_DOCUMENT else Intent.ACTION_OPEN_DOCUMENT).apply {
        addCategory(Intent.CATEGORY_OPENABLE)
        type = if (mime.isEmpty()) "*/*" else mime
      }
      activity.startActivityForResult(intent, REQ_FILE_PICKER)
      true
    } catch (_: Exception) {
      false
    }
  }

  private fun buildShortcutInfo(id: String, shortLabel: String, longLabel: String, route: String): ShortcutInfo {
    val launchIntent = Intent(activity, activity::class.java).apply {
      action = Intent.ACTION_VIEW
      putExtra(EXTRA_SHORTCUT_ID, id)
      putExtra(EXTRA_ROUTE, route)
    }
    return ShortcutInfo.Builder(activity, id)
      .setShortLabel(if (shortLabel.isNotEmpty()) shortLabel else id)
      .setLongLabel(if (longLabel.isNotEmpty()) longLabel else if (shortLabel.isNotEmpty()) shortLabel else id)
      .setIntent(launchIntent)
      .build()
  }

  fun setDynamicShortcuts(
    ids: Array<String>,
    shortLabels: Array<String>,
    longLabels: Array<String>,
    routes: Array<String>
  ): Boolean {
    if (Build.VERSION.SDK_INT < Build.VERSION_CODES.N_MR1) {
      return false
    }
    val sm = activity.getSystemService(ShortcutManager::class.java) ?: return false
    val count = ids.size.coerceAtMost(shortLabels.size)
    val list = ArrayList<ShortcutInfo>(count)
    for (i in 0 until count) {
      val longLabel = if (i < longLabels.size) longLabels[i] else shortLabels[i]
      val route = if (i < routes.size) routes[i] else ""
      list.add(buildShortcutInfo(ids[i], shortLabels[i], longLabel, route))
    }
    return try {
      sm.dynamicShortcuts = list
      true
    } catch (_: Exception) {
      false
    }
  }

  fun pushDynamicShortcut(id: String, shortLabel: String, longLabel: String, route: String): Boolean {
    if (Build.VERSION.SDK_INT < Build.VERSION_CODES.N_MR1 || id.isEmpty()) {
      return false
    }
    val sm = activity.getSystemService(ShortcutManager::class.java) ?: return false
    val info = buildShortcutInfo(id, shortLabel, longLabel, route)
    return try {
      if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
        sm.pushDynamicShortcut(info)
        true
      } else {
        sm.addDynamicShortcuts(listOf(info))
      }
    } catch (_: Exception) {
      false
    }
  }

  fun removeDynamicShortcuts(ids: Array<String>): Boolean {
    if (Build.VERSION.SDK_INT < Build.VERSION_CODES.N_MR1) {
      return false
    }
    val sm = activity.getSystemService(ShortcutManager::class.java) ?: return false
    return try {
      sm.removeDynamicShortcuts(ids.toList())
      true
    } catch (_: Exception) {
      false
    }
  }

  fun removeAllDynamicShortcuts(): Boolean {
    if (Build.VERSION.SDK_INT < Build.VERSION_CODES.N_MR1) {
      return false
    }
    val sm = activity.getSystemService(ShortcutManager::class.java) ?: return false
    return try {
      sm.removeAllDynamicShortcuts()
      true
    } catch (_: Exception) {
      false
    }
  }

  fun requestPinShortcut(id: String, shortLabel: String, longLabel: String, route: String): Boolean {
    if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O || id.isEmpty()) {
      return false
    }
    val sm = activity.getSystemService(ShortcutManager::class.java) ?: return false
    if (!sm.isRequestPinShortcutSupported) {
      return false
    }
    val info = buildShortcutInfo(id, shortLabel, longLabel, route)
    return try {
      sm.requestPinShortcut(info, null)
    } catch (_: Exception) {
      false
    }
  }

  fun getClipboardText(): String {
    val cm = activity.getSystemService(Context.CLIPBOARD_SERVICE) as? ClipboardManager ?: return ""
    val clip = cm.primaryClip ?: return ""
    if (clip.itemCount <= 0) {
      return ""
    }
    return clip.getItemAt(0).coerceToText(activity)?.toString() ?: ""
  }

  fun setClipboardText(text: String) {
    val cm = activity.getSystemService(Context.CLIPBOARD_SERVICE) as? ClipboardManager ?: return
    cm.setPrimaryClip(ClipData.newPlainText("Reflet", text))
  }

  fun restartApp() {
    val intent = activity.packageManager.getLaunchIntentForPackage(activity.packageName) ?: return
    intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TASK)
    activity.startActivity(intent)
    Runtime.getRuntime().exit(0)
  }

  companion object {
    const val EXTRA_ROUTE = "dev.reflet.extra.ROUTE"
    const val EXTRA_SHORTCUT_ID = "dev.reflet.extra.SHORTCUT_ID"
    const val REQ_FILE_PICKER = 0x5247

    private val hapticConstCache = java.util.concurrent.ConcurrentHashMap<String, Int>()

    private fun resolveHapticConstant(fieldName: String, fallback: Int): Int {
      hapticConstCache[fieldName]?.let { return it }
      val resolved = try {
        HapticFeedbackConstants::class.java.getField(fieldName).getInt(null)
      } catch (_: Exception) {
        fallback
      }
      hapticConstCache.putIfAbsent(fieldName, resolved)
      return resolved
    }
  }
}
