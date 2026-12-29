package dev.reflet.runtime

import android.Manifest
import android.app.Activity
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Person
import android.app.RemoteInput
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.BitmapFactory
import android.graphics.drawable.Icon
import android.os.Build
import android.os.Handler

/** Notification actions decoded from an [Intent] delivered to [RefletActivity]. */
internal class NotificationAction(
  val id: Int,
  val actionId: String,
  val payload: String,
  val replyText: String,
  val dismissed: Boolean
)

/** Notification channels, posting, progress / live-update styles, inline reply and action intents. */
internal class NotificationsBridge(
  private val activity: Activity,
  private val mainHandler: Handler
) {
  /** Returns the notification action carried by [intent], or `null` when it has none. */
  fun readAction(intent: Intent?): NotificationAction? {
    if (intent == null || !intent.hasExtra(EXTRA_NOTIF_ID)) {
      return null
    }
    val id = intent.getIntExtra(EXTRA_NOTIF_ID, 0)
    val actionId = intent.getStringExtra(EXTRA_NOTIF_ACTION_ID) ?: ""
    val payload = intent.getStringExtra(EXTRA_NOTIF_PAYLOAD) ?: ""
    val dismissed = intent.getBooleanExtra(EXTRA_NOTIF_DISMISSED, false)
    val remoteResults = RemoteInput.getResultsFromIntent(intent)
    val replyText = remoteResults?.getCharSequence(EXTRA_REMOTE_REPLY_KEY)?.toString() ?: ""
    return NotificationAction(id, actionId, payload, replyText, dismissed)
  }

  fun requestNotificationPermission(): Boolean {
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
      if (activity.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED) {
        return true
      }
      activity.requestPermissions(arrayOf(Manifest.permission.POST_NOTIFICATIONS), REQ_POST_NOTIFICATIONS)
      return false
    }
    return true
  }

  fun createNotificationChannel(
    id: String,
    name: String,
    description: String,
    urgency: Int,
    enableLights: Boolean,
    enableVibration: Boolean,
    showBadge: Boolean
  ): Boolean {
    if (id.isEmpty()) {
      return false
    }
    if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O) {
      return true
    }
    val nm = activity.getSystemService(Context.NOTIFICATION_SERVICE) as? NotificationManager ?: return false
    val importance = when (urgency) {
      0 -> NotificationManager.IMPORTANCE_LOW
      2 -> NotificationManager.IMPORTANCE_HIGH
      else -> NotificationManager.IMPORTANCE_DEFAULT
    }
    val chan = NotificationChannel(id, if (name.isEmpty()) id else name, importance).apply {
      if (description.isNotEmpty()) {
        this.description = description
      }
      this.enableLights(enableLights)
      this.enableVibration(enableVibration)
      setShowBadge(showBadge)
    }
    nm.createNotificationChannel(chan)
    return true
  }

  fun deleteNotificationChannel(id: String): Boolean {
    if (id.isEmpty()) {
      return false
    }
    if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O) {
      return true
    }
    val nm = activity.getSystemService(Context.NOTIFICATION_SERVICE) as? NotificationManager ?: return false
    nm.deleteNotificationChannel(id)
    return true
  }

  fun cancelAllNotifications(): Boolean {
    val nm = activity.getSystemService(Context.NOTIFICATION_SERVICE) as? NotificationManager ?: return false
    nm.cancelAll()
    return true
  }

  private fun applyLiveUpdateStyle(
    builder: Notification.Builder,
    progress: Int,
    maxProgress: Int,
    indeterminate: Boolean,
    shortCriticalText: String,
    requestPromotedOngoing: Boolean
  ) {
    builder.setOngoing(true)
    val clampedMax = maxProgress.coerceAtLeast(1)
    val clampedProgress = progress.coerceIn(0, clampedMax)
    if (Build.VERSION.SDK_INT >= 36) {
      try {
        val cls = builder.javaClass
        if (requestPromotedOngoing) {
          try {
            val m = cls.getMethod("setRequestPromotedOngoing", java.lang.Boolean.TYPE)
            m.invoke(builder, true)
          } catch (_: Exception) {
          }
        }
        if (shortCriticalText.isNotEmpty()) {
          try {
            val m = cls.getMethod("setShortCriticalText", CharSequence::class.java)
            m.invoke(builder, shortCriticalText)
          } catch (_: Exception) {
          }
        }
        val styleCls = Class.forName("android.app.Notification\$ProgressStyle")
        val styleObj = styleCls.getDeclaredConstructor().newInstance()
        styleCls.getMethod("setProgress", Integer.TYPE).invoke(styleObj, clampedProgress)
        try {
          styleCls.getMethod("setProgressIndeterminate", java.lang.Boolean.TYPE).invoke(styleObj, indeterminate)
        } catch (_: Exception) {
        }
        try {
          val segCls = Class.forName("android.app.Notification\$ProgressStyle\$Segment")
          val segObj = segCls.getDeclaredConstructor(Integer.TYPE).newInstance(clampedMax)
          styleCls.getMethod("addProgressSegment", segCls).invoke(styleObj, segObj)
        } catch (_: Exception) {
        }
        val setStyleMethod = cls.getMethod("setStyle", Notification.Style::class.java)
        setStyleMethod.invoke(builder, styleObj)
        return
      } catch (_: Exception) {
      }
    }
    builder.setProgress(clampedMax, clampedProgress, indeterminate)
  }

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
  ): Boolean {
    return showNotificationImpl(
      id, title, body, channelId, subText, bigText, imagePath, groupKey, payload, urgency, style, progress,
      maxProgress, indeterminate, onlyAlertOnce, ongoing, silent, autoCancel, isGroupSummary, badgeCount,
      scheduleDelayMs, actionIds, actionLabels, actionInlineReply, actionPlaceholders, shortCriticalText,
      requestPromotedOngoing
    )
  }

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
  ): Boolean {
    return showNotificationImpl(
      id, title, body, channelId, subText, bigText, imagePath, groupKey, payload, urgency, style, progress,
      maxProgress, indeterminate, onlyAlertOnce, ongoing, silent, autoCancel, isGroupSummary, badgeCount,
      scheduleDelayMs, actionIds, actionLabels, actionInlineReply, actionPlaceholders, "", false
    )
  }

  private fun showNotificationImpl(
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
  ): Boolean {
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU &&
      activity.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED
    ) {
      return false
    }
    val nm = activity.getSystemService(Context.NOTIFICATION_SERVICE) as? NotificationManager ?: return false
    val chan = if (channelId.isEmpty()) "default" else channelId
    val builder = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
      val importance = when {
        silent -> NotificationManager.IMPORTANCE_LOW
        urgency == 0 -> NotificationManager.IMPORTANCE_LOW
        urgency == 2 -> NotificationManager.IMPORTANCE_HIGH
        else -> NotificationManager.IMPORTANCE_DEFAULT
      }
      if (nm.getNotificationChannel(chan) == null) {
        val created = NotificationChannel(chan, chan, importance)
        if (silent) {
          created.setSound(null, null)
          created.enableVibration(false)
        }
        nm.createNotificationChannel(created)
      }
      Notification.Builder(activity, chan)
    } else {
      @Suppress("DEPRECATION")
      Notification.Builder(activity)
    }

    val iconId = activity.applicationInfo.icon.takeIf { it != 0 } ?: android.R.drawable.ic_dialog_info
    builder
      .setSmallIcon(iconId)
      .setContentTitle(title)
      .setContentText(body)
      .setAutoCancel(autoCancel)
      .setOnlyAlertOnce(onlyAlertOnce)
      .setOngoing(ongoing || style == 6)

    if (subText.isNotEmpty()) {
      builder.setSubText(subText)
    }
    if (groupKey.isNotEmpty()) {
      builder.setGroup(groupKey)
      builder.setGroupSummary(isGroupSummary)
    }
    if (badgeCount >= 0) {
      builder.setNumber(badgeCount)
    }
    if (silent && Build.VERSION.SDK_INT < Build.VERSION_CODES.O) {
      @Suppress("DEPRECATION")
      builder.setSound(null)
    }

    when (style) {
      1 -> {
        val detail = if (bigText.isNotEmpty()) bigText else body
        builder.style = Notification.BigTextStyle().bigText(detail)
      }
      2 -> {
        if (imagePath.isNotEmpty()) {
          val bmp = try {
            BitmapFactory.decodeFile(imagePath)
          } catch (_: Exception) {
            null
          }
          if (bmp != null) {
            builder.style = Notification.BigPictureStyle().bigPicture(bmp)
          }
        }
      }
      3 -> {
        val inbox = Notification.InboxStyle()
        val src = if (bigText.isNotEmpty()) bigText else body
        for (line in src.split('\n')) {
          inbox.addLine(line)
        }
        builder.style = inbox
      }
      4 -> {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
          val me = Person.Builder().setName(if (subText.isNotEmpty()) subText else title).build()
          val msgStyle = Notification.MessagingStyle(me)
          msgStyle.addMessage(if (bigText.isNotEmpty()) bigText else body, System.currentTimeMillis(), me)
          builder.style = msgStyle
        } else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
          @Suppress("DEPRECATION")
          val msgStyle = Notification.MessagingStyle(if (subText.isNotEmpty()) subText else title)
          @Suppress("DEPRECATION")
          msgStyle.addMessage(if (bigText.isNotEmpty()) bigText else body, System.currentTimeMillis(), title)
          builder.style = msgStyle
        } else {
          val detail = if (bigText.isNotEmpty()) bigText else body
          builder.style = Notification.BigTextStyle().bigText(detail)
        }
      }
      5 -> {
        if (requestPromotedOngoing) {
          applyLiveUpdateStyle(builder, progress, maxProgress, indeterminate, shortCriticalText, true)
        } else {
          builder.setProgress(maxProgress, progress.coerceAtLeast(0), indeterminate)
        }
      }
      6 -> {
        builder.setOngoing(true)
      }
      7 -> {
        applyLiveUpdateStyle(builder, progress, maxProgress, indeterminate, shortCriticalText, true)
      }
    }

    val tapFlags = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
      PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE
    } else {
      PendingIntent.FLAG_UPDATE_CURRENT
    }
    val tapIntent = Intent(activity, activity::class.java).apply {
      addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_CLEAR_TOP)
      putExtra(EXTRA_NOTIF_ID, id)
      putExtra(EXTRA_NOTIF_ACTION_ID, "")
      putExtra(EXTRA_NOTIF_PAYLOAD, payload)
      putExtra(EXTRA_NOTIF_DISMISSED, false)
    }
    builder.setContentIntent(PendingIntent.getActivity(activity, id * 10, tapIntent, tapFlags))

    val actionCount = actionIds.size
      .coerceAtMost(actionLabels.size)
      .coerceAtMost(3)
    for (i in 0 until actionCount) {
      val aId = actionIds[i]
      val aLabel = actionLabels[i]
      val isReply = i < actionInlineReply.size && actionInlineReply[i]
      val placeholder = if (i < actionPlaceholders.size) actionPlaceholders[i] else ""
      val actIntent = Intent(activity, activity::class.java).apply {
        addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_CLEAR_TOP)
        putExtra(EXTRA_NOTIF_ID, id)
        putExtra(EXTRA_NOTIF_ACTION_ID, aId)
        putExtra(EXTRA_NOTIF_PAYLOAD, payload)
        putExtra(EXTRA_NOTIF_DISMISSED, false)
      }
      val actFlags = if (isReply && Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
        PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_MUTABLE
      } else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
        PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE
      } else {
        PendingIntent.FLAG_UPDATE_CURRENT
      }
      val pi = PendingIntent.getActivity(activity, id * 10 + i + 1, actIntent, actFlags)
      val actionBuilder = Notification.Action.Builder(Icon.createWithResource(activity, iconId), aLabel, pi)
      if (isReply) {
        val ri = RemoteInput.Builder(EXTRA_REMOTE_REPLY_KEY)
          .setLabel(if (placeholder.isNotEmpty()) placeholder else aLabel)
          .build()
        actionBuilder.addRemoteInput(ri)
      }
      builder.addAction(actionBuilder.build())
    }

    val notif = builder.build()
    if (scheduleDelayMs > 0L) {
      mainHandler.postDelayed({
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU ||
          activity.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED
        ) {
          nm.notify(id, notif)
        }
      }, scheduleDelayMs)
    } else {
      nm.notify(id, notif)
    }
    return true
  }

  fun showNotification(id: Int, title: String, body: String, channelId: String, urgency: Int): Boolean {
    return showNotificationRich(
      id = id,
      title = title,
      body = body,
      channelId = channelId,
      subText = "",
      bigText = "",
      imagePath = "",
      groupKey = "",
      payload = "",
      urgency = urgency,
      style = 0,
      progress = 0,
      maxProgress = 0,
      indeterminate = false,
      onlyAlertOnce = false,
      ongoing = false,
      silent = false,
      autoCancel = true,
      isGroupSummary = false,
      badgeCount = -1,
      scheduleDelayMs = 0L,
      actionIds = emptyArray(),
      actionLabels = emptyArray(),
      actionInlineReply = BooleanArray(0),
      actionPlaceholders = emptyArray()
    )
  }

  fun cancelNotification(id: Int): Boolean {
    val nm = activity.getSystemService(Context.NOTIFICATION_SERVICE) as? NotificationManager ?: return false
    nm.cancel(id)
    return true
  }

  companion object {
    private const val REQ_POST_NOTIFICATIONS = 0x5246
    private const val EXTRA_NOTIF_ID = "dev.reflet.extra.NOTIF_ID"
    private const val EXTRA_NOTIF_ACTION_ID = "dev.reflet.extra.NOTIF_ACTION_ID"
    private const val EXTRA_NOTIF_PAYLOAD = "dev.reflet.extra.NOTIF_PAYLOAD"
    private const val EXTRA_NOTIF_DISMISSED = "dev.reflet.extra.NOTIF_DISMISSED"
    private const val EXTRA_REMOTE_REPLY_KEY = "dev.reflet.extra.REPLY_TEXT"
  }
}
