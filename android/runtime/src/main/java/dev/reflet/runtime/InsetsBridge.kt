package dev.reflet.runtime

import android.app.Activity
import android.app.UiModeManager
import android.content.Context
import android.content.res.Configuration
import android.graphics.Color
import android.provider.Settings
import android.os.Build
import android.view.View
import android.view.WindowInsets
import android.view.WindowInsetsAnimation
import android.view.WindowInsetsController
import android.view.WindowManager
import android.view.accessibility.AccessibilityManager

/**
 * Window insets, IME insets animation, edge-to-edge setup, system bar appearance, plus the display / theme /
 * accessibility queries that [RefletActivity] pushes to native code.
 *
 * Insets are reported in dp via [onInsets] / [onImeInsets] (top, right, bottom, left).
 */
internal class InsetsBridge(
  private val activity: Activity,
  private val density: () -> Float,
  private val isReady: () -> Boolean,
  private val onInsets: (top: Float, right: Float, bottom: Float, left: Float) -> Unit,
  private val onImeInsets: (top: Float, right: Float, bottom: Float, left: Float) -> Unit
) {
  // Accessibility listeners for live screen-reader toggle updates.
  private var a11yTouchListener: AccessibilityManager.TouchExplorationStateChangeListener? = null
  private var a11yStateListener: AccessibilityManager.AccessibilityStateChangeListener? = null

  /** True edge-to-edge configuration (API 29-36+). */
  fun configureEdgeToEdge() {
    val window = activity.window
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
      window.setDecorFitsSystemWindows(false)
    }
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
      window.isNavigationBarContrastEnforced = false
      window.isStatusBarContrastEnforced = false
    }
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.LOLLIPOP && Build.VERSION.SDK_INT < 35) {
      @Suppress("DEPRECATION")
      window.statusBarColor = Color.TRANSPARENT
      @Suppress("DEPRECATION")
      window.navigationBarColor = Color.TRANSPARENT
    }
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
      val attrs = window.attributes
      attrs.layoutInDisplayCutoutMode =
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
          WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS
        } else {
          WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES
        }
      window.attributes = attrs
    }
  }

  /** Installs the insets listener and (API 30+) the IME insets animation callback on [view]. */
  fun install(view: View) {
    view.setOnApplyWindowInsetsListener { _: View, insets: WindowInsets ->
      if (isReady()) {
        val inv = 1.0f / density()
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
          val bars = insets.getInsets(WindowInsets.Type.systemBars() or WindowInsets.Type.displayCutout())
          onInsets(bars.top * inv, bars.right * inv, bars.bottom * inv, bars.left * inv)
          val ime = insets.getInsets(WindowInsets.Type.ime())
          onImeInsets(ime.top * inv, ime.right * inv, ime.bottom * inv, ime.left * inv)
        } else {
          @Suppress("DEPRECATION")
          onInsets(
            insets.systemWindowInsetTop * inv,
            insets.systemWindowInsetRight * inv,
            insets.systemWindowInsetBottom * inv,
            insets.systemWindowInsetLeft * inv
          )
        }
      }
      insets
    }
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
      view.setWindowInsetsAnimationCallback(
        object : WindowInsetsAnimation.Callback(DISPATCH_MODE_STOP) {
          override fun onProgress(
            insets: WindowInsets,
            runningAnimations: MutableList<WindowInsetsAnimation>
          ): WindowInsets {
            if (isReady()) {
              var hasIme = false
              for (i in 0 until runningAnimations.size) {
                if ((runningAnimations[i].typeMask and WindowInsets.Type.ime()) != 0) {
                  hasIme = true
                  break
                }
              }
              if (hasIme) {
                val inv = 1.0f / density()
                val ime = insets.getInsets(WindowInsets.Type.ime())
                onImeInsets(ime.top * inv, ime.right * inv, ime.bottom * inv, ime.left * inv)
              }
            }
            return insets
          }

          override fun onEnd(animation: WindowInsetsAnimation) {
            if (isReady() && (animation.typeMask and WindowInsets.Type.ime()) != 0) {
              val rootInsets = view.rootWindowInsets ?: return
              val inv = 1.0f / density()
              val ime = rootInsets.getInsets(WindowInsets.Type.ime())
              onImeInsets(ime.top * inv, ime.right * inv, ime.bottom * inv, ime.left * inv)
            }
          }
        }
      )
    }
  }

  fun setSystemBarsStyle(lightStatusBar: Boolean, lightNavBar: Boolean) {
    activity.runOnUiThread {
      val window = activity.window
      if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
        val controller = window.insetsController ?: return@runOnUiThread
        var mask = 0
        var flags = 0
        mask = mask or WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS
        if (lightStatusBar) {
          flags = flags or WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS
        }
        mask = mask or WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS
        if (lightNavBar) {
          flags = flags or WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS
        }
        controller.setSystemBarsAppearance(flags, mask)
      } else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
        @Suppress("DEPRECATION")
        var vis = window.decorView.systemUiVisibility
        @Suppress("DEPRECATION")
        vis = if (lightStatusBar) {
          vis or View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR
        } else {
          vis and View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR.inv()
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
          @Suppress("DEPRECATION")
          vis = if (lightNavBar) {
            vis or View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR
          } else {
            vis and View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR.inv()
          }
        }
        @Suppress("DEPRECATION")
        window.decorView.systemUiVisibility = vis
      }
    }
  }

  fun isNightMode(config: Configuration = activity.resources.configuration): Boolean {
    return if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
      (config.uiMode and Configuration.UI_MODE_NIGHT_MASK) == Configuration.UI_MODE_NIGHT_YES
    } else {
      false
    }
  }

  fun isDynamicColorSupported(): Boolean = Build.VERSION.SDK_INT >= Build.VERSION_CODES.S

  fun resolveAccentArgb(): Int {
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
      return try {
        activity.resources.getColor(android.R.color.system_accent1_500, activity.theme)
      } catch (_: Exception) {
        Color.parseColor("#0286FF")
      }
    }
    return Color.parseColor("#0286FF")
  }

  fun resolveDynamicPalette(): IntArray {
    val resources = activity.resources
    val theme = activity.theme
    val fallbackAccent = Color.parseColor("#0286FF")
    val fallbackNeutral = Color.parseColor("#757575")
    val fallbackNeutralVariant = Color.parseColor("#607D8B")
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
      return intArrayOf(
        try { resources.getColor(android.R.color.system_accent1_500, theme) } catch (_: Exception) { fallbackAccent },
        try { resources.getColor(android.R.color.system_accent2_500, theme) } catch (_: Exception) { fallbackAccent },
        try { resources.getColor(android.R.color.system_accent3_500, theme) } catch (_: Exception) { fallbackAccent },
        try { resources.getColor(android.R.color.system_neutral1_500, theme) } catch (_: Exception) { fallbackNeutral },
        try { resources.getColor(android.R.color.system_neutral2_500, theme) } catch (_: Exception) { fallbackNeutralVariant }
      )
    }
    return intArrayOf(fallbackAccent, fallbackAccent, fallbackAccent, fallbackNeutral, fallbackNeutralVariant)
  }

  fun resolveContrast(): Float {
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
      return try {
        val umm = activity.getSystemService(Context.UI_MODE_SERVICE) as? UiModeManager
        umm?.contrast ?: 0.0f
      } catch (_: Exception) {
        0.0f
      }
    }
    return 0.0f
  }

  fun resolveReducedMotion(): Boolean {
    return try {
      val resolver = activity.contentResolver
      val animatorScale = Settings.Global.getFloat(resolver, Settings.Global.ANIMATOR_DURATION_SCALE, 1.0f)
      val transitionScale = Settings.Global.getFloat(resolver, Settings.Global.TRANSITION_ANIMATION_SCALE, 1.0f)
      animatorScale == 0.0f || transitionScale == 0.0f
    } catch (_: Exception) {
      false
    }
  }

  fun resolveReducedBlur(): Boolean {
    try {
      if (Settings.Global.getInt(activity.contentResolver, "disable_window_blurs", 0) != 0) {
        return true
      }
    } catch (_: Exception) {
    }
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
      try {
        val wm = activity.getSystemService(Context.WINDOW_SERVICE) as? WindowManager
        if (wm != null && !wm.isCrossWindowBlurEnabled) {
          return true
        }
      } catch (_: Exception) {
      }
    }
    if (Build.VERSION.SDK_INT >= 37) {
      try {
        val umm = activity.getSystemService(Context.UI_MODE_SERVICE)
        if (umm != null) {
          val m = umm.javaClass.getMethod("isReducedBlurEnabled")
          return (m.invoke(umm) as? Boolean) ?: false
        }
      } catch (_: Exception) {
      }
    }
    return false
  }

  fun isScreenReaderActive(): Boolean {
    val am = activity.getSystemService(Context.ACCESSIBILITY_SERVICE) as? AccessibilityManager ?: return false
    return am.isEnabled && am.isTouchExplorationEnabled
  }

  fun resolvePostureHint(config: Configuration = activity.resources.configuration): Int {
    // 0=unknown/flat, 1=tabletop/half-opened, 2=book, 3=compact, 4=expanded/desktop
    return when {
      config.smallestScreenWidthDp >= 840 -> 4
      config.smallestScreenWidthDp >= 600 -> {
        if (config.orientation == Configuration.ORIENTATION_LANDSCAPE) 2 else 1
      }
      else -> 3
    }
  }

  /** Subscribes [onChanged] to screen-reader / accessibility state changes. */
  fun registerAccessibilityListeners(onChanged: () -> Unit) {
    val am = activity.getSystemService(Context.ACCESSIBILITY_SERVICE) as? AccessibilityManager
    if (am != null) {
      val touchListener = AccessibilityManager.TouchExplorationStateChangeListener { onChanged() }
      val stateListener = AccessibilityManager.AccessibilityStateChangeListener { onChanged() }
      a11yTouchListener = touchListener
      a11yStateListener = stateListener
      am.addTouchExplorationStateChangeListener(touchListener)
      am.addAccessibilityStateChangeListener(stateListener)
    }
  }

  fun unregisterAccessibilityListeners() {
    val am = activity.getSystemService(Context.ACCESSIBILITY_SERVICE) as? AccessibilityManager
    if (am != null) {
      a11yTouchListener?.let { am.removeTouchExplorationStateChangeListener(it) }
      a11yStateListener?.let { am.removeAccessibilityStateChangeListener(it) }
    }
    a11yTouchListener = null
    a11yStateListener = null
  }

  fun announceAccessibility(view: View?, text: String, assertive: Boolean): Boolean {
    if (view == null) {
      return false
    }
    activity.runOnUiThread {
      if (assertive) {
        view.accessibilityLiveRegion = View.ACCESSIBILITY_LIVE_REGION_ASSERTIVE
      }
      @Suppress("DEPRECATION")
      view.announceForAccessibility(text)
    }
    return true
  }
}
