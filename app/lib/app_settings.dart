// Playtime Guard - persisted app preferences (theme, notifications, app lock).
import 'package:flutter/foundation.dart';
import 'package:shared_preferences/shared_preferences.dart';

class AppSettings {
  static final ValueNotifier<bool> darkMode = ValueNotifier<bool>(false);
  static final ValueNotifier<bool> notifications = ValueNotifier<bool>(true);
  static final ValueNotifier<bool> biometricLock = ValueNotifier<bool>(false);

  static Future<void> load() async {
    try {
      final prefs = await SharedPreferences.getInstance();
      darkMode.value = prefs.getBool('pref_dark_mode') ?? false;
      notifications.value = prefs.getBool('pref_notifications') ?? true;
      biometricLock.value = prefs.getBool('pref_biometric_lock') ?? false;
    } catch (_) {}
  }

  static Future<void> setDarkMode(bool value) async {
    darkMode.value = value;
    try {
      final prefs = await SharedPreferences.getInstance();
      await prefs.setBool('pref_dark_mode', value);
    } catch (_) {}
  }

  static Future<void> setNotifications(bool value) async {
    notifications.value = value;
    try {
      final prefs = await SharedPreferences.getInstance();
      await prefs.setBool('pref_notifications', value);
    } catch (_) {}
  }

  static Future<void> setBiometricLock(bool value) async {
    biometricLock.value = value;
    try {
      final prefs = await SharedPreferences.getInstance();
      await prefs.setBool('pref_biometric_lock', value);
    } catch (_) {}
  }
}
