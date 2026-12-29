package dev.reflet.runtime

import android.app.Activity
import android.content.Context
import android.os.Build
import android.view.KeyEvent
import android.view.inputmethod.BaseInputConnection
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.ExtractedText
import android.view.inputmethod.ExtractedTextRequest
import android.view.inputmethod.InputConnection
import android.view.inputmethod.InputMethodManager
import android.view.inputmethod.TextAttribute
import android.view.SurfaceView

internal object ImeUtf8 {
  fun utf8ByteOffsetToUtf16(str: String, byteOffset: Int): Int {
    if (byteOffset <= 0 || str.isEmpty()) return 0
    var bytes = 0
    var i = 0
    while (i < str.length) {
      val cp = str.codePointAt(i)
      val cpBytes = when {
        cp < 0x80 -> 1
        cp < 0x800 -> 2
        cp < 0x10000 -> 3
        else -> 4
      }
      if (bytes + cpBytes > byteOffset) break
      bytes += cpBytes
      i += Character.charCount(cp)
    }
    return i
  }

  fun utf16OffsetToUtf8Byte(str: String, utf16Offset: Int): Int {
    val clamped = utf16Offset.coerceIn(0, str.length)
    var bytes = 0
    var i = 0
    while (i < clamped) {
      val cp = str.codePointAt(i)
      bytes += when {
        cp < 0x80 -> 1
        cp < 0x800 -> 2
        cp < 0x10000 -> 3
        else -> 4
      }
      i += Character.charCount(cp)
    }
    return bytes
  }

  fun utf16LenToCodePointsBefore(str: String, endOffset: Int, utf16Count: Int): Int {
    if (utf16Count <= 0 || endOffset <= 0) return 0
    val start = (endOffset - utf16Count).coerceAtLeast(0)
    return str.codePointCount(start, endOffset.coerceIn(0, str.length))
  }

  fun utf16LenToCodePointsAfter(str: String, startOffset: Int, utf16Count: Int): Int {
    if (utf16Count <= 0 || startOffset >= str.length) return 0
    val safeStart = startOffset.coerceAtLeast(0)
    val end = (safeStart + utf16Count).coerceAtMost(str.length)
    return str.codePointCount(safeStart, end)
  }

  fun byteCount(str: String): Int = utf16OffsetToUtf8Byte(str, str.length)
}

internal class RefletSurfaceView(
  context: Context,
  internal val onImeEventEx: (
    type: Int,
    text: String,
    cursorStart: Int,
    cursorEnd: Int,
    deleteBefore: Int,
    deleteAfter: Int,
    actionCode: Int
  ) -> Boolean,
  internal val onDispatchKey: (event: KeyEvent) -> Boolean
) : SurfaceView(context) {
  var imeInputType: Int = 0
  var imeCapitalization: Int = 3  // Sentences
  var imeAction: Int = 0          // Unspecified
  var imeFlags: Int = 0x0F        // AutoCorrect | Suggestions | Emoji | NoFullscreen

  val mirrorText: StringBuilder = StringBuilder()
  var selStart: Int = 0
  var selEnd: Int = 0
  var compStart: Int = -1
  var compEnd: Int = -1
  internal var batchDepth: Int = 0

  init {
    isFocusable = true
    isFocusableInTouchMode = true
  }

  fun updateMirrorState(text: String, selStartBytes: Int, selEndBytes: Int, compStartBytes: Int, compEndBytes: Int) {
    mirrorText.setLength(0)
    mirrorText.append(text)
    selStart = ImeUtf8.utf8ByteOffsetToUtf16(text, selStartBytes).coerceIn(0, text.length)
    selEnd = ImeUtf8.utf8ByteOffsetToUtf16(text, selEndBytes).coerceIn(0, text.length)
    if (compStartBytes >= 0 && compEndBytes > compStartBytes) {
      compStart = ImeUtf8.utf8ByteOffsetToUtf16(text, compStartBytes).coerceIn(0, text.length)
      compEnd = ImeUtf8.utf8ByteOffsetToUtf16(text, compEndBytes).coerceIn(compStart, text.length)
    } else {
      compStart = -1
      compEnd = -1
    }
    if (batchDepth == 0) {
      val imm = context.getSystemService(Context.INPUT_METHOD_SERVICE) as? InputMethodManager
      imm?.updateSelection(this, selStart, selEnd, compStart, compEnd)
    }
  }

  internal fun notifySelectionChanged() {
    if (batchDepth == 0) {
      val imm = context.getSystemService(Context.INPUT_METHOD_SERVICE) as? InputMethodManager
      imm?.updateSelection(this, selStart, selEnd, compStart, compEnd)
    }
  }

  override fun onCheckIsTextEditor(): Boolean = true

  private fun buildAndroidInputType(): Int {
    // Matches reflet::ImeInputType enum order.
    var type = when (imeInputType) {
      1 -> android.text.InputType.TYPE_CLASS_TEXT or android.text.InputType.TYPE_TEXT_FLAG_MULTI_LINE
      2 -> android.text.InputType.TYPE_CLASS_NUMBER
      3 -> android.text.InputType.TYPE_CLASS_NUMBER or android.text.InputType.TYPE_NUMBER_FLAG_DECIMAL
      4 -> android.text.InputType.TYPE_CLASS_NUMBER or android.text.InputType.TYPE_NUMBER_FLAG_SIGNED
      5 -> android.text.InputType.TYPE_CLASS_NUMBER or
        android.text.InputType.TYPE_NUMBER_FLAG_SIGNED or
        android.text.InputType.TYPE_NUMBER_FLAG_DECIMAL
      6 -> android.text.InputType.TYPE_CLASS_PHONE
      7 -> android.text.InputType.TYPE_CLASS_TEXT or android.text.InputType.TYPE_TEXT_VARIATION_EMAIL_ADDRESS
      8 -> android.text.InputType.TYPE_CLASS_TEXT or android.text.InputType.TYPE_TEXT_VARIATION_URI
      9 -> android.text.InputType.TYPE_CLASS_TEXT or android.text.InputType.TYPE_TEXT_VARIATION_PASSWORD
      10 -> android.text.InputType.TYPE_CLASS_TEXT or android.text.InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD
      11 -> android.text.InputType.TYPE_CLASS_NUMBER or android.text.InputType.TYPE_NUMBER_VARIATION_PASSWORD
      12 -> android.text.InputType.TYPE_CLASS_TEXT or android.text.InputType.TYPE_TEXT_VARIATION_PERSON_NAME
      13 -> android.text.InputType.TYPE_CLASS_TEXT or android.text.InputType.TYPE_TEXT_VARIATION_POSTAL_ADDRESS
      14 -> android.text.InputType.TYPE_CLASS_DATETIME or android.text.InputType.TYPE_DATETIME_VARIATION_NORMAL
      15 -> android.text.InputType.TYPE_CLASS_DATETIME or android.text.InputType.TYPE_DATETIME_VARIATION_DATE
      16 -> android.text.InputType.TYPE_CLASS_DATETIME or android.text.InputType.TYPE_DATETIME_VARIATION_TIME
      else -> android.text.InputType.TYPE_CLASS_TEXT
    }
    if ((type and android.text.InputType.TYPE_MASK_CLASS) == android.text.InputType.TYPE_CLASS_TEXT) {
      val autoCorrect = (imeFlags and (1 shl 0)) != 0
      val suggestions = (imeFlags and (1 shl 1)) != 0
      val isPassword = imeInputType == 9 || imeInputType == 10
      if (!isPassword) {
        when (imeCapitalization) {
          1 -> type = type or android.text.InputType.TYPE_TEXT_FLAG_CAP_CHARACTERS
          2 -> type = type or android.text.InputType.TYPE_TEXT_FLAG_CAP_WORDS
          3 -> type = type or android.text.InputType.TYPE_TEXT_FLAG_CAP_SENTENCES
        }
        if (autoCorrect) {
          type = type or android.text.InputType.TYPE_TEXT_FLAG_AUTO_CORRECT
        }
      }
      if (!suggestions || isPassword) {
        type = type or android.text.InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
      }
    }
    return type
  }

  private fun buildAndroidImeOptions(): Int {
    // Matches reflet::ImeAction enum order.
    var opts = when (imeAction) {
      1 -> EditorInfo.IME_ACTION_NONE
      2 -> EditorInfo.IME_ACTION_DONE
      3 -> EditorInfo.IME_ACTION_GO
      4 -> EditorInfo.IME_ACTION_SEARCH
      5 -> EditorInfo.IME_ACTION_SEND
      6 -> EditorInfo.IME_ACTION_NEXT
      7 -> EditorInfo.IME_ACTION_PREVIOUS
      8 -> EditorInfo.IME_ACTION_UNSPECIFIED
      else -> if (imeInputType == 1) EditorInfo.IME_ACTION_UNSPECIFIED else EditorInfo.IME_ACTION_DONE
    }
    val noFullscreen = (imeFlags and (1 shl 3)) != 0
    val noLearning = (imeFlags and (1 shl 4)) != 0
    val forceAscii = (imeFlags and (1 shl 5)) != 0
    if (noFullscreen) {
      opts = opts or EditorInfo.IME_FLAG_NO_EXTRACT_UI or EditorInfo.IME_FLAG_NO_FULLSCREEN
    }
    if (noLearning && Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
      opts = opts or EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING
    }
    if (forceAscii) {
      opts = opts or EditorInfo.IME_FLAG_FORCE_ASCII
    }
    return opts
  }

  override fun onCreateInputConnection(outAttrs: EditorInfo): InputConnection {
    outAttrs.inputType = buildAndroidInputType()
    outAttrs.imeOptions = buildAndroidImeOptions()
    outAttrs.initialSelStart = selStart.coerceIn(0, mirrorText.length)
    outAttrs.initialSelEnd = selEnd.coerceIn(0, mirrorText.length)
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
      outAttrs.setInitialSurroundingText(mirrorText.toString())
    }
    return RefletInputConnection(this)
  }
}


/**
 * [InputConnection] bridging the platform IME to the Reflet text-input pipeline.
 *
 * The connection edits the UTF-16 mirror kept by [RefletSurfaceView] and forwards UTF-8 offsets to native code.
 */
internal class RefletInputConnection(private val view: RefletSurfaceView) : BaseInputConnection(view, true) {
  private val mirrorText: StringBuilder
    get() = view.mirrorText
  private var selStart: Int
    get() = view.selStart
    set(value) {
      view.selStart = value
    }
  private var selEnd: Int
    get() = view.selEnd
    set(value) {
      view.selEnd = value
    }
  private var compStart: Int
    get() = view.compStart
    set(value) {
      view.compStart = value
    }
  private var compEnd: Int
    get() = view.compEnd
    set(value) {
      view.compEnd = value
    }
  private var batchDepth: Int
    get() = view.batchDepth
    set(value) {
      view.batchDepth = value
    }

  private fun notifySelectionChanged() = view.notifySelectionChanged()

  private fun onImeEventEx(
    type: Int,
    text: String,
    cursorStart: Int,
    cursorEnd: Int,
    deleteBefore: Int,
    deleteAfter: Int,
    actionCode: Int
  ): Boolean = view.onImeEventEx(type, text, cursorStart, cursorEnd, deleteBefore, deleteAfter, actionCode)

  private fun onDispatchKey(event: KeyEvent): Boolean = view.onDispatchKey(event)

  private fun mapEditorActionToReflet(actionCode: Int): Int = when (actionCode) {
    EditorInfo.IME_ACTION_NONE -> 1
    EditorInfo.IME_ACTION_DONE -> 2
    EditorInfo.IME_ACTION_GO -> 3
    EditorInfo.IME_ACTION_SEARCH -> 4
    EditorInfo.IME_ACTION_SEND -> 5
    EditorInfo.IME_ACTION_NEXT -> 6
    EditorInfo.IME_ACTION_PREVIOUS -> 7
    else -> 0
  }

  override fun beginBatchEdit(): Boolean {
    batchDepth++
    return true
  }

  override fun endBatchEdit(): Boolean {
    if (batchDepth > 0) batchDepth--
    if (batchDepth == 0) {
      notifySelectionChanged()
    }
    return batchDepth > 0
  }

  override fun getTextBeforeCursor(n: Int, flags: Int): CharSequence {
    val len = mirrorText.length
    val start = selStart.coerceAtMost(selEnd).coerceIn(0, len)
    val from = (start - n.coerceAtLeast(0)).coerceAtLeast(0)
    return mirrorText.substring(from, start)
  }

  override fun getTextAfterCursor(n: Int, flags: Int): CharSequence {
    val len = mirrorText.length
    val end = selStart.coerceAtLeast(selEnd).coerceIn(0, len)
    val to = (end + n.coerceAtLeast(0)).coerceAtMost(len)
    return mirrorText.substring(end, to)
  }

  override fun getSelectedText(flags: Int): CharSequence? {
    val len = mirrorText.length
    val s = selStart.coerceAtMost(selEnd).coerceIn(0, len)
    val e = selStart.coerceAtLeast(selEnd).coerceIn(0, len)
    return if (s == e) null else mirrorText.substring(s, e)
  }

  override fun getExtractedText(request: ExtractedTextRequest?, flags: Int): ExtractedText {
    val out = ExtractedText()
    out.text = mirrorText.toString()
    out.startOffset = 0
    out.selectionStart = selStart.coerceIn(0, mirrorText.length)
    out.selectionEnd = selEnd.coerceIn(0, mirrorText.length)
    return out
  }

  override fun setComposingText(text: CharSequence?, newCursorPosition: Int): Boolean {
    val s = text?.toString() ?: ""
    val len = mirrorText.length
    val replaceStart: Int
    val replaceEnd: Int
    if (compStart >= 0 && compEnd >= compStart && compEnd <= len) {
      replaceStart = compStart
      replaceEnd = compEnd
    } else {
      replaceStart = selStart.coerceAtMost(selEnd).coerceIn(0, len)
      replaceEnd = selStart.coerceAtLeast(selEnd).coerceIn(0, len)
    }
    mirrorText.replace(replaceStart, replaceEnd, s)
    val newCompEnd = replaceStart + s.length
    val cursorInMirror = if (newCursorPosition > 0) {
      (newCompEnd + newCursorPosition - 1).coerceIn(0, mirrorText.length)
    } else {
      (replaceStart + newCursorPosition).coerceIn(0, mirrorText.length)
    }
    val cursorInPreeditUtf16 = (cursorInMirror - replaceStart).coerceIn(0, s.length)
    val cursorInPreeditUtf8 = ImeUtf8.utf16OffsetToUtf8Byte(s, cursorInPreeditUtf16)

    if (s.isNotEmpty()) {
      compStart = replaceStart
      compEnd = newCompEnd
    } else {
      compStart = -1
      compEnd = -1
    }
    selStart = cursorInMirror
    selEnd = cursorInMirror
    onImeEventEx(1, s, cursorInPreeditUtf8, cursorInPreeditUtf8, 0, 0, 0)
    return true
  }

  override fun setComposingRegion(start: Int, end: Int): Boolean {
    val len = mirrorText.length
    val s = start.coerceAtMost(end).coerceIn(0, len)
    val e = start.coerceAtLeast(end).coerceIn(0, len)
    if (s == e) {
      compStart = -1
      compEnd = -1
      return true
    }
    val full = mirrorText.toString()
    val sUtf8 = ImeUtf8.utf16OffsetToUtf8Byte(full, s)
    val eUtf8 = ImeUtf8.utf16OffsetToUtf8Byte(full, e)
    compStart = s
    compEnd = e
    onImeEventEx(6, "", sUtf8, eUtf8, 0, 0, 0)
    return true
  }

  override fun commitText(text: CharSequence?, newCursorPosition: Int): Boolean {
    val s = text?.toString() ?: ""
    val len = mirrorText.length
    val replaceStart: Int
    val replaceEnd: Int
    if (compStart >= 0 && compEnd >= compStart && compEnd <= len) {
      replaceStart = compStart
      replaceEnd = compEnd
    } else {
      replaceStart = selStart.coerceAtMost(selEnd).coerceIn(0, len)
      replaceEnd = selStart.coerceAtLeast(selEnd).coerceIn(0, len)
    }
    mirrorText.replace(replaceStart, replaceEnd, s)
    compStart = -1
    compEnd = -1
    val insertEnd = replaceStart + s.length
    val newSel = if (newCursorPosition > 0) {
      (insertEnd + newCursorPosition - 1).coerceIn(0, mirrorText.length)
    } else {
      (replaceStart + newCursorPosition).coerceIn(0, mirrorText.length)
    }
    selStart = newSel
    selEnd = newSel
    val utf8Len = ImeUtf8.byteCount(s)
    onImeEventEx(2, s, utf8Len, utf8Len, 0, 0, 0)
    notifySelectionChanged()
    return true
  }

  override fun finishComposingText(): Boolean {
    val len = mirrorText.length
    if (compStart >= 0 && compEnd > compStart && compEnd <= len) {
      val pending = mirrorText.substring(compStart, compEnd)
      val utf8Len = ImeUtf8.byteCount(pending)
      compStart = -1
      compEnd = -1
      onImeEventEx(2, pending, utf8Len, utf8Len, 0, 0, 0)
    } else {
      compStart = -1
      compEnd = -1
    }
    return true
  }

  override fun deleteSurroundingText(beforeLength: Int, afterLength: Int): Boolean {
    val full = mirrorText.toString()
    val len = full.length
    val s = selStart.coerceAtMost(selEnd).coerceIn(0, len)
    val e = selStart.coerceAtLeast(selEnd).coerceIn(0, len)
    val beforeCp = ImeUtf8.utf16LenToCodePointsBefore(full, s, beforeLength)
    val afterCp = ImeUtf8.utf16LenToCodePointsAfter(full, e, afterLength)
    val delFrom = (s - beforeLength.coerceAtLeast(0)).coerceAtLeast(0)
    val delTo = (e + afterLength.coerceAtLeast(0)).coerceAtMost(len)
    if (s != e && beforeLength <= 1 && afterLength == 0) {
      mirrorText.delete(s, e)
      selStart = s
      selEnd = s
    } else {
      if (delTo > e) mirrorText.delete(e, delTo)
      if (s > delFrom) mirrorText.delete(delFrom, s)
      selStart = delFrom
      selEnd = delFrom
    }
    compStart = -1
    compEnd = -1
    onImeEventEx(4, "", 0, 0, beforeCp, afterCp, 0)
    notifySelectionChanged()
    return true
  }

  override fun deleteSurroundingTextInCodePoints(beforeLength: Int, afterLength: Int): Boolean {
    val beforeCp = beforeLength.coerceAtLeast(0)
    val afterCp = afterLength.coerceAtLeast(0)
    val full = mirrorText.toString()
    val len = full.length
    val s = selStart.coerceAtMost(selEnd).coerceIn(0, len)
    val e = selStart.coerceAtLeast(selEnd).coerceIn(0, len)
    val delFrom = try {
      full.offsetByCodePoints(s, -beforeCp)
    } catch (_: Exception) {
      0
    }
    val delTo = try {
      full.offsetByCodePoints(e, afterCp)
    } catch (_: Exception) {
      len
    }
    if (s != e && beforeCp <= 1 && afterCp == 0) {
      mirrorText.delete(s, e)
      selStart = s
      selEnd = s
    } else {
      if (delTo > e) mirrorText.delete(e, delTo)
      if (s > delFrom) mirrorText.delete(delFrom, s)
      selStart = delFrom
      selEnd = delFrom
    }
    compStart = -1
    compEnd = -1
    onImeEventEx(4, "", 0, 0, beforeCp, afterCp, 0)
    notifySelectionChanged()
    return true
  }

  override fun setSelection(start: Int, end: Int): Boolean {
    val full = mirrorText.toString()
    val len = full.length
    val s = start.coerceIn(0, len)
    val e = end.coerceIn(0, len)
    selStart = s
    selEnd = e
    compStart = -1
    compEnd = -1
    val sUtf8 = ImeUtf8.utf16OffsetToUtf8Byte(full, s)
    val eUtf8 = ImeUtf8.utf16OffsetToUtf8Byte(full, e)
    onImeEventEx(5, "", sUtf8, eUtf8, 0, 0, 0)
    notifySelectionChanged()
    return true
  }

  override fun replaceText(
    start: Int,
    end: Int,
    text: CharSequence,
    newCursorPosition: Int,
    textAttribute: TextAttribute?
  ): Boolean {
    val s = text.toString()
    val full = mirrorText.toString()
    val len = full.length
    val rs = start.coerceAtMost(end).coerceIn(0, len)
    val re = start.coerceAtLeast(end).coerceIn(0, len)
    val sUtf8 = ImeUtf8.utf16OffsetToUtf8Byte(full, rs)
    val eUtf8 = ImeUtf8.utf16OffsetToUtf8Byte(full, re)
    mirrorText.replace(rs, re, s)
    compStart = -1
    compEnd = -1
    val insEnd = rs + s.length
    val newSel = if (newCursorPosition > 0) {
      (insEnd + newCursorPosition - 1).coerceIn(0, mirrorText.length)
    } else {
      (rs + newCursorPosition).coerceIn(0, mirrorText.length)
    }
    selStart = newSel
    selEnd = newSel
    onImeEventEx(7, s, sUtf8, eUtf8, 0, 0, 0)
    notifySelectionChanged()
    return true
  }

  override fun sendKeyEvent(event: KeyEvent): Boolean {
    val handled = onDispatchKey(event)
    if (event.action == KeyEvent.ACTION_DOWN) {
      if (event.keyCode == KeyEvent.KEYCODE_DEL) {
        val len = mirrorText.length
        val s = selStart.coerceAtMost(selEnd).coerceIn(0, len)
        val e = selStart.coerceAtLeast(selEnd).coerceIn(0, len)
        if (s != e) {
          mirrorText.delete(s, e)
          selStart = s
          selEnd = s
        } else if (s > 0) {
          val prev = try {
            Character.offsetByCodePoints(mirrorText, s, -1)
          } catch (_: Exception) {
            s - 1
          }
          mirrorText.delete(prev, s)
          selStart = prev
          selEnd = prev
        }
        compStart = -1
        compEnd = -1
        notifySelectionChanged()
      }
    }
    return handled || super.sendKeyEvent(event)
  }

  override fun performEditorAction(actionCode: Int): Boolean {
    finishComposingText()
    val mapped = mapEditorActionToReflet(actionCode)
    onImeEventEx(8, "", 0, 0, 0, 0, mapped)
    if (actionCode == EditorInfo.IME_ACTION_DONE ||
      actionCode == EditorInfo.IME_ACTION_GO ||
      actionCode == EditorInfo.IME_ACTION_SEARCH ||
      actionCode == EditorInfo.IME_ACTION_SEND
    ) {
      val imm = view.context.getSystemService(Context.INPUT_METHOD_SERVICE) as? InputMethodManager
      imm?.hideSoftInputFromWindow(view.windowToken, 0)
      view.clearFocus()
    }
    return true
  }
}

/** Soft-keyboard control used by the JNI-facing methods on [RefletActivity]. */
internal class ImeBridge(
  private val activity: Activity,
  private val viewProvider: () -> RefletSurfaceView?
) {
  fun setImeEnabled(enabled: Boolean) {
    activity.runOnUiThread {
      val view = viewProvider() ?: return@runOnUiThread
      val imm = activity.getSystemService(Context.INPUT_METHOD_SERVICE) as? InputMethodManager ?: return@runOnUiThread
      if (enabled) {
        view.requestFocus()
        imm.showSoftInput(view, InputMethodManager.SHOW_IMPLICIT)
      } else {
        imm.hideSoftInputFromWindow(view.windowToken, 0)
        view.clearFocus()
      }
    }
  }

  fun setImeInputConfig(inputType: Int, capitalization: Int, action: Int, flags: Int) {
    activity.runOnUiThread {
      val view = viewProvider() ?: return@runOnUiThread
      val changed =
        view.imeInputType != inputType ||
          view.imeCapitalization != capitalization ||
          view.imeAction != action ||
          view.imeFlags != flags
      view.imeInputType = inputType
      view.imeCapitalization = capitalization
      view.imeAction = action
      view.imeFlags = flags
      if (changed && view.hasFocus()) {
        val imm = activity.getSystemService(Context.INPUT_METHOD_SERVICE) as? InputMethodManager
        imm?.restartInput(view)
      }
    }
  }

  fun setImeTextState(
    text: String,
    selStartBytes: Int,
    selEndBytes: Int,
    compStartBytes: Int,
    compEndBytes: Int
  ) {
    activity.runOnUiThread {
      val view = viewProvider() ?: return@runOnUiThread
      view.updateMirrorState(text, selStartBytes, selEndBytes, compStartBytes, compEndBytes)
    }
  }
}
