// Playtime Guard - local notifications for session timers and device events.
import 'package:flutter_local_notifications/flutter_local_notifications.dart';
import 'package:timezone/data/latest.dart' as tzdata;
import 'package:timezone/timezone.dart' as tz;

class NotifyService {
  NotifyService._();

  static final NotifyService instance = NotifyService._();

  final FlutterLocalNotificationsPlugin _plugin =
      FlutterLocalNotificationsPlugin();
  bool _ready = false;
  bool enabled = true;

  Future<void> init() async {
    if (_ready) return;
    try {
      tzdata.initializeTimeZones();
      try {
        // The server schedules everything in Cairo time; match it so the
        // scheduled wall-clock time lands on the same moment on the phone.
        tz.setLocalLocation(tz.getLocation('Africa/Cairo'));
      } catch (_) {}
      const android = AndroidInitializationSettings('@mipmap/ic_launcher');
      const settings = InitializationSettings(android: android);
      await _plugin.initialize(settings: settings);
      try {
        final androidPlugin = _plugin.resolvePlatformSpecificImplementation<
            AndroidFlutterLocalNotificationsPlugin>();
        await androidPlugin?.requestNotificationsPermission();
      } catch (_) {
        // Older Android versions do not need a runtime permission.
      }
      _ready = true;
    } catch (_) {
      // Notifications are optional; the app keeps working without them.
      _ready = false;
    }
  }

  NotificationDetails _details(String channelId, String channelName) {
    return NotificationDetails(
      android: AndroidNotificationDetails(
        channelId,
        channelName,
        channelDescription: 'إشعارات Playtime Guard',
        importance: Importance.max,
        priority: Priority.high,
      ),
    );
  }

  Future<void> showNow(int id, String title, String body) async {
    if (!enabled || !_ready) return;
    try {
      await _plugin.show(
        id: id,
        title: title,
        body: body,
        notificationDetails: _details('pg_events', 'تنبيهات فورية'),
      );
    } catch (_) {}
  }

  Future<void> scheduleAt(
    int id,
    DateTime when,
    String title,
    String body,
  ) async {
    if (!enabled || !_ready) return;
    if (!when.isAfter(DateTime.now())) return;
    try {
      await _plugin.zonedSchedule(
        id: id,
        title: title,
        body: body,
        scheduledDate: tz.TZDateTime.from(when, tz.local),
        notificationDetails: _details('pg_sessions', 'مواعيد الجلسات'),
        androidScheduleMode: AndroidScheduleMode.inexactAllowWhileIdle,
      );
    } catch (_) {}
  }

  Future<void> cancel(int id) async {
    if (!_ready) return;
    try {
      await _plugin.cancel(id: id);
    } catch (_) {}
  }
}
