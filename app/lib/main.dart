import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_localizations/flutter_localizations.dart';
import 'package:http/http.dart' as http;
import 'package:local_auth/local_auth.dart';
import 'package:path_provider/path_provider.dart';
import 'package:share_plus/share_plus.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'app_settings.dart';
import 'notify.dart';

Future<void> main() async {
  WidgetsFlutterBinding.ensureInitialized();
  await AppSettings.load();
  await NotifyService.instance.init();
  runApp(const PlaytimeGuardApp());
}

class PlaytimeGuardApp extends StatefulWidget {
  const PlaytimeGuardApp({super.key});

  @override
  State<PlaytimeGuardApp> createState() => _PlaytimeGuardAppState();
}

class _PlaytimeGuardAppState extends State<PlaytimeGuardApp> {
  @override
  void initState() {
    super.initState();
    NotifyService.instance.enabled = AppSettings.notifications.value;
    AppSettings.notifications.addListener(_syncNotifications);
  }

  @override
  void dispose() {
    AppSettings.notifications.removeListener(_syncNotifications);
    super.dispose();
  }

  void _syncNotifications() {
    NotifyService.instance.enabled = AppSettings.notifications.value;
  }

  ThemeData _buildTheme(Brightness brightness) {
    final dark = brightness == Brightness.dark;
    final scheme = ColorScheme.fromSeed(
      seedColor: const Color(0xFF5B4BDB),
      brightness: brightness,
    );
    final background = dark ? const Color(0xFF121016) : const Color(0xFFF6F4FC);
    return ThemeData(
      useMaterial3: true,
      colorScheme: scheme,
      scaffoldBackgroundColor: background,
      appBarTheme: AppBarTheme(
        backgroundColor: background,
        surfaceTintColor: Colors.transparent,
        elevation: 0,
        centerTitle: false,
        titleTextStyle: TextStyle(
          color: scheme.onSurface,
          fontSize: 20,
          fontWeight: FontWeight.w800,
        ),
      ),
      inputDecorationTheme: InputDecorationTheme(
        border: const OutlineInputBorder(),
        filled: true,
        fillColor: dark ? scheme.surfaceContainerHighest : Colors.white,
      ),
      filledButtonTheme: FilledButtonThemeData(
        style: FilledButton.styleFrom(
          minimumSize: const Size(0, 48),
          shape: RoundedRectangleBorder(
            borderRadius: BorderRadius.circular(14),
          ),
          textStyle: const TextStyle(
            fontSize: 15,
            fontWeight: FontWeight.w700,
          ),
        ),
      ),
      outlinedButtonTheme: OutlinedButtonThemeData(
        style: OutlinedButton.styleFrom(
          minimumSize: const Size(0, 48),
          shape: RoundedRectangleBorder(
            borderRadius: BorderRadius.circular(14),
          ),
          textStyle: const TextStyle(
            fontSize: 15,
            fontWeight: FontWeight.w700,
          ),
        ),
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    return ValueListenableBuilder<bool>(
      valueListenable: AppSettings.darkMode,
      builder: (context, dark, _) {
        return MaterialApp(
          title: 'Playtime Guard',
          debugShowCheckedModeBanner: false,
          locale: const Locale('ar'),
          supportedLocales: const [Locale('ar'), Locale('en')],
          localizationsDelegates: const [
            GlobalMaterialLocalizations.delegate,
            GlobalWidgetsLocalizations.delegate,
            GlobalCupertinoLocalizations.delegate,
          ],
          theme: _buildTheme(Brightness.light),
          darkTheme: _buildTheme(Brightness.dark),
          themeMode: dark ? ThemeMode.dark : ThemeMode.light,
          home: const AppRoot(),
        );
      },
    );
  }
}

// ---------------------------------------------------------------------------
// API client
// ---------------------------------------------------------------------------
class ApiException implements Exception {
  ApiException(this.message, [this.statusCode]);
  final String message;
  final int? statusCode;

  @override
  String toString() => message;
}

class ApiClient {
  ApiClient({required this.baseUrl, this.token});

  final String baseUrl;
  String? token;

  static String normalizeBaseUrl(String raw) {
    var value = raw.trim();
    if (value.isEmpty) return '';
    if (!value.startsWith('http://') && !value.startsWith('https://')) {
      value = 'http://$value';
    }
    while (value.endsWith('/')) {
      value = value.substring(0, value.length - 1);
    }
    return value;
  }

  Future<Map<String, dynamic>> _request(
    String method,
    String path, [
    Map<String, dynamic>? body,
  ]) async {
    final uri = Uri.parse('$baseUrl$path');
    final client = http.Client();
    try {
      final request = http.Request(method, uri);
      request.headers['Content-Type'] = 'application/json; charset=utf-8';
      request.headers['Accept'] = 'application/json';
      if (token != null && token!.isNotEmpty) {
        request.headers['Authorization'] = 'Bearer ${token!}';
      }
      if (body != null) {
        request.bodyBytes = utf8.encode(jsonEncode(body));
      }
      final streamed = await client
          .send(request)
          .timeout(const Duration(seconds: 15));
      final response = await http.Response.fromStream(streamed)
          .timeout(const Duration(seconds: 15));
      Map<String, dynamic> data = <String, dynamic>{};
      if (response.bodyBytes.isNotEmpty) {
        try {
          final decoded = jsonDecode(utf8.decode(response.bodyBytes));
          if (decoded is Map<String, dynamic>) {
            data = decoded;
          } else if (decoded is Map) {
            data = Map<String, dynamic>.from(decoded);
          }
        } catch (_) {
          // Non-JSON response (proxy error page, wrong URL, ...).
        }
      }
      if (response.statusCode >= 200 && response.statusCode < 300) {
        return data;
      }
      final serverMessage = data['error']?.toString();
      final message = (serverMessage != null && serverMessage.isNotEmpty)
          ? serverMessage
          : 'خطأ من السيرفر (${response.statusCode})';
      throw ApiException(message, response.statusCode);
    } on ApiException {
      rethrow;
    } on TimeoutException {
      throw ApiException('انتهت مهلة الاتصال بالسيرفر — جرّب تاني');
    } on SocketException {
      throw ApiException('تعذر الاتصال بالسيرفر — اتأكد من العنوان والإنترنت');
    } on http.ClientException {
      throw ApiException('تعذر الاتصال بالسيرفر — اتأكد من العنوان والإنترنت');
    } on FormatException {
      throw ApiException('عنوان السيرفر غير صحيح');
    } finally {
      client.close();
    }
  }

  Future<Map<String, dynamic>> login(String pin) =>
      _request('POST', '/api/admin/login', {'pin': pin});

  Future<Map<String, dynamic>> overview() =>
      _request('GET', '/api/admin/overview');

  Future<Map<String, dynamic>> startSession(
    int deviceId,
    int minutes, {
    String customerName = '',
    String customerPhone = '',
  }) =>
      _request('POST', '/api/admin/sessions/start', {
        'device_id': deviceId,
        'duration_min': minutes,
        'customer_name': customerName,
        'customer_phone': customerPhone,
      });

  Future<Map<String, dynamic>> extendSession(int sessionId, int minutes) =>
      _request('POST', '/api/admin/sessions/$sessionId/extend', {
        'minutes': minutes,
      });

  Future<Map<String, dynamic>> stopSession(int sessionId, String action) =>
      _request('POST', '/api/admin/sessions/$sessionId/stop', {
        'action': action,
      });

  Future<Map<String, dynamic>> renameDevice(int deviceId, String name) =>
      _request('POST', '/api/admin/devices/$deviceId/rename', {'name': name});

  Future<Map<String, dynamic>> deviceCommand(
    int deviceId,
    String type, {
    String? text,
    String? action,
  }) =>
      _request('POST', '/api/admin/devices/$deviceId/command', {
        'type': type,
        if (text != null) 'text': text,
        if (action != null) 'action': action,
      });

  Future<Map<String, dynamic>> stats({int days = 7}) =>
      _request('GET', '/api/admin/stats?days=$days');

  Future<Map<String, dynamic>> sessions({
    int limit = 100,
    String? q,
    int? deviceId,
    String? date,
  }) {
    final params = <String, String>{'limit': '$limit'};
    final query = q?.trim() ?? '';
    if (query.isNotEmpty) params['q'] = query;
    if (deviceId != null) params['device_id'] = '$deviceId';
    if (date != null && date.isNotEmpty) params['date'] = date;
    final qs = Uri(queryParameters: params).query;
    return _request('GET', '/api/admin/sessions?$qs');
  }

  Future<Map<String, dynamic>> customers({String q = ''}) {
    final query = q.trim();
    final qs = query.isEmpty
        ? ''
        : '?q=${Uri.encodeQueryComponent(query)}';
    return _request('GET', '/api/admin/customers$qs');
  }

  Future<String> fetchText(
    String path, {
    Map<String, String>? params,
  }) async {
    var uri = Uri.parse('$baseUrl$path');
    if (params != null && params.isNotEmpty) {
      uri = uri.replace(queryParameters: params);
    }
    final client = http.Client();
    try {
      final request = http.Request('GET', uri);
      request.headers['Accept'] = '*/*';
      if (token != null && token!.isNotEmpty) {
        request.headers['Authorization'] = 'Bearer ${token!}';
      }
      final streamed =
          await client.send(request).timeout(const Duration(seconds: 30));
      final response = await http.Response.fromStream(streamed)
          .timeout(const Duration(seconds: 30));
      if (response.statusCode >= 200 && response.statusCode < 300) {
        return utf8.decode(response.bodyBytes);
      }
      var message = 'خطأ من السيرفر (${response.statusCode})';
      try {
        final decoded = jsonDecode(utf8.decode(response.bodyBytes));
        if (decoded is Map && decoded['error'] != null) {
          message = decoded['error'].toString();
        }
      } catch (_) {}
      throw ApiException(message, response.statusCode);
    } on ApiException {
      rethrow;
    } on TimeoutException {
      throw ApiException('انتهت مهلة الاتصال بالسيرفر — جرّب تاني');
    } on SocketException {
      throw ApiException('تعذر الاتصال بالسيرفر — اتأكد من العنوان والإنترنت');
    } on http.ClientException {
      throw ApiException('تعذر الاتصال بالسيرفر — اتأكد من العنوان والإنترنت');
    } finally {
      client.close();
    }
  }

  Future<Map<String, dynamic>> getSettings() =>
      _request('GET', '/api/admin/settings');

  Future<Map<String, dynamic>> updateSettings(Map<String, dynamic> values) =>
      _request('PUT', '/api/admin/settings', values);

  Future<Map<String, dynamic>> changePin(String currentPin, String newPin) =>
      _request('POST', '/api/admin/change-pin', {
        'current_pin': currentPin,
        'new_pin': newPin,
      });

  Future<Map<String, dynamic>> logout() =>
      _request('POST', '/api/admin/logout', {});
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
double _toDouble(dynamic value, [double fallback = 0]) {
  if (value is num) return value.toDouble();
  return double.tryParse('${value ?? ''}') ?? fallback;
}

int _toInt(dynamic value, [int fallback = 0]) {
  if (value is num) return value.toInt();
  return int.tryParse('${value ?? ''}') ?? fallback;
}

Map<String, dynamic> _asMap(dynamic value) {
  if (value is Map<String, dynamic>) return value;
  if (value is Map) return Map<String, dynamic>.from(value);
  return <String, dynamic>{};
}

List<Map<String, dynamic>> _asMapList(dynamic value) {
  if (value is List) {
    return value.whereType<Map>().map((e) => Map<String, dynamic>.from(e)).toList();
  }
  return <Map<String, dynamic>>[];
}

String money(num value) => value.toStringAsFixed(2);

String formatClock(int totalSeconds) {
  final seconds = totalSeconds < 0 ? 0 : totalSeconds;
  final h = seconds ~/ 3600;
  final m = (seconds % 3600) ~/ 60;
  final s = seconds % 60;
  String two(int n) => n.toString().padLeft(2, '0');
  if (h > 0) return '${two(h)}:${two(m)}:${two(s)}';
  return '${two(m)}:${two(s)}';
}

String formatMinutes(int minutes) {
  if (minutes < 60) return '$minutes دقيقة';
  final h = minutes ~/ 60;
  final m = minutes % 60;
  if (m == 0) {
    if (h == 1) return 'ساعة';
    if (h == 2) return 'ساعتين';
    return '$h ساعات';
  }
  return '$h س ${m} د';
}

String formatDateTime(double unixSeconds) {
  if (unixSeconds <= 0) return '-';
  final dt = DateTime.fromMillisecondsSinceEpoch((unixSeconds * 1000).round());
  String two(int n) => n.toString().padLeft(2, '0');
  return '${dt.year}/${two(dt.month)}/${two(dt.day)} - ${two(dt.hour)}:${two(dt.minute)}';
}

const List<String> kPowerActionLabels = [
  'قفل اللعبة فقط',
  'وضع الراحة',
  'إطفاء الجهاز',
];

String powerActionLabel(String? action) {
  switch (action) {
    case 'rest_mode':
      return 'وضع الراحة';
    case 'turn_off':
      return 'إطفاء الجهاز';
    default:
      return 'قفل اللعبة فقط';
  }
}

String stateLabel(String state) {
  switch (state) {
    case 'running':
      return 'المؤقت شغال';
    case 'armed':
      return 'المؤقت مستني تشغيل اللعبة';
    case 'paused':
      return 'المؤقت متوقف مؤقتًا';
    case 'expiring':
      return 'جاري إنهاء الوقت';
    default:
      return 'جاهز';
  }
}

void _showSnack(BuildContext context, String message, {bool error = false}) {
  if (!context.mounted) return;
  final messenger = ScaffoldMessenger.of(context);
  messenger.hideCurrentSnackBar();
  messenger.showSnackBar(
    SnackBar(
      content: Text(message),
      backgroundColor: error ? Colors.red.shade700 : null,
      behavior: SnackBarBehavior.floating,
    ),
  );
}

String dateOnly(DateTime dt) {
  String two(int n) => n.toString().padLeft(2, '0');
  return '${dt.year.toString().padLeft(4, '0')}-${two(dt.month)}-${two(dt.day)}';
}

String formatHours(num minutes) {
  final total = minutes.round();
  return formatMinutes(total < 1 && minutes > 0 ? 1 : total);
}

/// Writes [content] to a temp file and opens the Android share sheet so the
/// file can be sent to WhatsApp / Drive / Excel. Falls back to the clipboard.
Future<String> saveAndShare({
  required String content,
  required String filename,
  required String shareText,
}) async {
  try {
    final dir = await getTemporaryDirectory();
    final file = File('${dir.path}/$filename');
    await file.writeAsString(content);
    await SharePlus.instance.share(
      ShareParams(files: [XFile(file.path)], text: shareText),
    );
    return 'shared';
  } catch (_) {
    try {
      await Clipboard.setData(ClipboardData(text: content));
      return 'copied';
    } catch (_) {
      return 'failed';
    }
  }
}

// ---------------------------------------------------------------------------
// Root: login / shell
// ---------------------------------------------------------------------------
class AppRoot extends StatefulWidget {
  const AppRoot({super.key});

  @override
  State<AppRoot> createState() => _AppRootState();
}

class _AppRootState extends State<AppRoot> with WidgetsBindingObserver {
  bool _loading = true;
  String _serverUrl = '';
  String _token = '';
  String _shopName = 'Playtime Guard';
  String? _notice;
  final LocalAuthentication _auth = LocalAuthentication();
  bool _biometricEnabled = false;
  bool _unlocked = true;
  bool _authenticating = false;
  String? _lockMessage;
  DateTime? _backgroundedAt;

  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addObserver(this);
    _biometricEnabled = AppSettings.biometricLock.value;
    AppSettings.biometricLock.addListener(_onLockPrefChanged);
    _loadPrefs();
  }

  @override
  void dispose() {
    AppSettings.biometricLock.removeListener(_onLockPrefChanged);
    WidgetsBinding.instance.removeObserver(this);
    super.dispose();
  }

  void _onLockPrefChanged() {
    final enabled = AppSettings.biometricLock.value;
    if (!mounted) return;
    setState(() {
      _biometricEnabled = enabled;
      if (!enabled) _unlocked = true;
    });
  }

  @override
  void didChangeAppLifecycleState(AppLifecycleState state) {
    if (!_biometricEnabled || _token.isEmpty) return;
    if (state == AppLifecycleState.paused || state == AppLifecycleState.hidden) {
      _backgroundedAt ??= DateTime.now();
    } else if (state == AppLifecycleState.resumed) {
      final at = _backgroundedAt;
      _backgroundedAt = null;
      if (_unlocked && at != null && DateTime.now().difference(at).inSeconds >= 20) {
        setState(() => _unlocked = false);
      }
      if (!_unlocked) _promptBiometric();
    }
  }

  Future<void> _promptBiometric() async {
    if (_authenticating || !_biometricEnabled) return;
    _authenticating = true;
    try {
      var supported = true;
      try {
        supported = await _auth.isDeviceSupported();
      } catch (_) {
        supported = false;
      }
      if (!supported) {
        if (!mounted) return;
        setState(() {
          _unlocked = true;
          _lockMessage = null;
        });
        return;
      }
      final ok = await _auth.authenticate(
        localizedReason: 'افتح Playtime Guard بالبصمة أو قفل الشاشة',
        persistAcrossBackgrounding: true,
      );
      if (!mounted) return;
      if (ok) {
        setState(() {
          _unlocked = true;
          _lockMessage = null;
        });
      } else {
        setState(() => _lockMessage = 'محتاج تأكيد هويتك عشان تفتح التطبيق');
      }
    } catch (_) {
      if (!mounted) return;
      setState(() => _lockMessage = 'تعذر فتح قفل الجهاز — جرّب تاني');
    } finally {
      _authenticating = false;
    }
  }

  Future<void> _loadPrefs() async {
    final prefs = await SharedPreferences.getInstance();
    if (!mounted) return;
    final token = prefs.getString('admin_token') ?? '';
    final serverUrl = prefs.getString('server_url') ?? '';
    final shouldLock =
        AppSettings.biometricLock.value && token.isNotEmpty && serverUrl.isNotEmpty;
    setState(() {
      _serverUrl = serverUrl;
      _token = token;
      _shopName = prefs.getString('shop_name') ?? 'Playtime Guard';
      _biometricEnabled = AppSettings.biometricLock.value;
      _unlocked = !shouldLock;
      _loading = false;
    });
    if (shouldLock) {
      WidgetsBinding.instance.addPostFrameCallback((_) => _promptBiometric());
    }
  }

  Future<void> _onLoggedIn(String serverUrl, String token, String shopName) async {
    final prefs = await SharedPreferences.getInstance();
    await prefs.setString('server_url', serverUrl);
    await prefs.setString('admin_token', token);
    await prefs.setString('shop_name', shopName);
    if (!mounted) return;
    setState(() {
      _serverUrl = serverUrl;
      _token = token;
      _shopName = shopName;
      _notice = null;
      _unlocked = true;
    });
  }

  Future<void> _onShopNameChanged(String name) async {
    final prefs = await SharedPreferences.getInstance();
    await prefs.setString('shop_name', name);
    if (!mounted) return;
    setState(() => _shopName = name);
  }

  Future<void> _onLogout({String? notice}) async {
    final prefs = await SharedPreferences.getInstance();
    await prefs.remove('admin_token');
    if (!mounted) return;
    setState(() {
      _token = '';
      _notice = notice;
      _unlocked = true;
    });
  }

  Future<void> _lockLogout() async {
    await _onLogout();
  }

  @override
  Widget build(BuildContext context) {
    if (_loading) {
      return const Scaffold(body: Center(child: CircularProgressIndicator()));
    }
    if (_token.isEmpty || _serverUrl.isEmpty) {
      return LoginPage(
        initialServerUrl: _serverUrl,
        notice: _notice,
        onLoggedIn: _onLoggedIn,
      );
    }
    if (_biometricEnabled && !_unlocked) {
      return _LockScreen(
        message: _lockMessage,
        busy: _authenticating,
        onUnlock: _promptBiometric,
        onLogout: _lockLogout,
      );
    }
    return DashboardShell(
      key: ValueKey('shell-$_serverUrl-$_token'),
      baseUrl: _serverUrl,
      token: _token,
      shopName: _shopName,
      onShopNameChanged: _onShopNameChanged,
      onLogout: () => _onLogout(notice: 'تم تسجيل الخروج'),
      onUnauthorized: () => _onLogout(notice: 'انتهت صلاحية الجلسة — سجل الدخول تاني'),
    );
  }
}

class _LockScreen extends StatelessWidget {
  const _LockScreen({
    required this.message,
    required this.busy,
    required this.onUnlock,
    required this.onLogout,
  });

  final String? message;
  final bool busy;
  final VoidCallback onUnlock;
  final VoidCallback onLogout;

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    return Scaffold(
      body: SafeArea(
        child: Center(
          child: Padding(
            padding: const EdgeInsets.all(28),
            child: Column(
              mainAxisSize: MainAxisSize.min,
              children: [
                Icon(Icons.fingerprint_rounded, size: 72, color: scheme.primary),
                const SizedBox(height: 14),
                const Text(
                  'Playtime Guard مقفول',
                  style: TextStyle(fontSize: 22, fontWeight: FontWeight.w900),
                ),
                const SizedBox(height: 8),
                Text(
                  message ?? 'اضغط لتأكيد هويتك بالبصمة أو قفل الشاشة',
                  textAlign: TextAlign.center,
                  style: TextStyle(color: scheme.onSurfaceVariant),
                ),
                const SizedBox(height: 20),
                FilledButton.icon(
                  onPressed: busy ? null : onUnlock,
                  icon: const Icon(Icons.lock_open_rounded),
                  label: Text(busy ? 'جاري التحقق...' : 'فتح التطبيق'),
                ),
                const SizedBox(height: 8),
                TextButton(
                  onPressed: busy ? null : onLogout,
                  child: const Text('تسجيل الخروج'),
                ),
              ],
            ),
          ),
        ),
      ),
    );
  }
}

class LoginPage extends StatefulWidget {
  const LoginPage({
    super.key,
    required this.initialServerUrl,
    required this.onLoggedIn,
    this.notice,
  });

  final String initialServerUrl;
  final String? notice;
  final Future<void> Function(String serverUrl, String token, String shopName)
      onLoggedIn;

  @override
  State<LoginPage> createState() => _LoginPageState();
}

class _LoginPageState extends State<LoginPage> {
  late final TextEditingController _serverController;
  final TextEditingController _pinController = TextEditingController();
  bool _busy = false;
  bool _obscurePin = true;
  String? _error;

  @override
  void initState() {
    super.initState();
    _serverController = TextEditingController(text: widget.initialServerUrl);
  }

  @override
  void dispose() {
    _serverController.dispose();
    _pinController.dispose();
    super.dispose();
  }

  Future<void> _submit() async {
    final server = ApiClient.normalizeBaseUrl(_serverController.text);
    final pin = _pinController.text.trim();
    if (server.isEmpty) {
      setState(() => _error = 'اكتب عنوان السيرفر الأول');
      return;
    }
    if (pin.isEmpty) {
      setState(() => _error = 'اكتب الرقم السري');
      return;
    }
    setState(() {
      _busy = true;
      _error = null;
    });
    try {
      final api = ApiClient(baseUrl: server);
      final result = await api.login(pin);
      final token = result['token']?.toString() ?? '';
      if (token.isEmpty) {
        throw ApiException('رد غير متوقع من السيرفر');
      }
      final shopName = result['shop_name']?.toString() ?? 'Playtime Guard';
      await widget.onLoggedIn(server, token, shopName);
    } on ApiException catch (e) {
      if (!mounted) return;
      setState(() => _error = e.message);
    } catch (_) {
      if (!mounted) return;
      setState(() => _error = 'تعذر الاتصال بالسيرفر — اتأكد من العنوان والإنترنت');
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    return Scaffold(
      body: SafeArea(
        child: Center(
          child: SingleChildScrollView(
            padding: const EdgeInsets.all(24),
            child: ConstrainedBox(
              constraints: const BoxConstraints(maxWidth: 460),
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  CircleAvatar(
                    radius: 42,
                    backgroundColor: scheme.primary.withOpacity(0.12),
                    child: Icon(Icons.sports_esports_rounded,
                        size: 46, color: scheme.primary),
                  ),
                  const SizedBox(height: 16),
                  const Text(
                    'Playtime Guard',
                    textAlign: TextAlign.center,
                    style: TextStyle(fontSize: 28, fontWeight: FontWeight.w900),
                  ),
                  const SizedBox(height: 6),
                  Text(
                    'تحكم في وقت البلايستيشن 4 عن بعد من موبايلك',
                    textAlign: TextAlign.center,
                    style: TextStyle(color: scheme.onSurfaceVariant),
                  ),
                  const SizedBox(height: 24),
                  if (widget.notice != null) ...[
                    Container(
                      padding: const EdgeInsets.all(12),
                      decoration: BoxDecoration(
                        color: scheme.tertiaryContainer.withOpacity(0.7),
                        borderRadius: BorderRadius.circular(12),
                      ),
                      child: Text(
                        widget.notice!,
                        textAlign: TextAlign.center,
                        style: TextStyle(color: scheme.onTertiaryContainer),
                      ),
                    ),
                    const SizedBox(height: 12),
                  ],
                  Card(
                    elevation: 0,
                    shape: RoundedRectangleBorder(
                      borderRadius: BorderRadius.circular(20),
                      side: BorderSide(color: scheme.outlineVariant),
                    ),
                    child: Padding(
                      padding: const EdgeInsets.all(18),
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.stretch,
                        children: [
                          TextField(
                            controller: _serverController,
                            keyboardType: TextInputType.url,
                            textDirection: TextDirection.ltr,
                            decoration: const InputDecoration(
                              labelText: 'عنوان السيرفر',
                              hintText: 'http://your-server:8080',
                              prefixIcon: Icon(Icons.dns_rounded),
                            ),
                          ),
                          const SizedBox(height: 14),
                          TextField(
                            controller: _pinController,
                            obscureText: _obscurePin,
                            keyboardType: TextInputType.number,
                            onSubmitted: (_) => _busy ? null : _submit(),
                            decoration: InputDecoration(
                              labelText: 'الرقم السري للأدمن',
                              prefixIcon: const Icon(Icons.lock_rounded),
                              suffixIcon: IconButton(
                                tooltip: _obscurePin ? 'إظهار' : 'إخفاء',
                                icon: Icon(_obscurePin
                                    ? Icons.visibility_rounded
                                    : Icons.visibility_off_rounded),
                                onPressed: () =>
                                    setState(() => _obscurePin = !_obscurePin),
                              ),
                            ),
                          ),
                          if (_error != null) ...[
                            const SizedBox(height: 12),
                            Container(
                              padding: const EdgeInsets.all(10),
                              decoration: BoxDecoration(
                                color: Colors.red.shade50,
                                borderRadius: BorderRadius.circular(12),
                              ),
                              child: Text(
                                _error!,
                                style: TextStyle(color: Colors.red.shade800),
                              ),
                            ),
                          ],
                          const SizedBox(height: 16),
                          FilledButton.icon(
                            onPressed: _busy ? null : _submit,
                            icon: _busy
                                ? const SizedBox(
                                    width: 18,
                                    height: 18,
                                    child: CircularProgressIndicator(strokeWidth: 2),
                                  )
                                : const Icon(Icons.login_rounded),
                            label: Text(_busy ? 'جاري الدخول...' : 'تسجيل الدخول'),
                          ),
                        ],
                      ),
                    ),
                  ),
                  const SizedBox(height: 14),
                  Text(
                    'الرقم السري الافتراضي 1234 — غيّره من الإعدادات بعد أول دخول.\nلازم البلايستيشن يكون متصل بنفس السيرفر ومشغّل بيلود GoldHEN.',
                    textAlign: TextAlign.center,
                    style: TextStyle(fontSize: 12.5, color: scheme.onSurfaceVariant),
                  ),
                ],
              ),
            ),
          ),
        ),
      ),
    );
  }
}

class DashboardShell extends StatefulWidget {
  const DashboardShell({
    super.key,
    required this.baseUrl,
    required this.token,
    required this.shopName,
    required this.onShopNameChanged,
    required this.onLogout,
    required this.onUnauthorized,
  });

  final String baseUrl;
  final String token;
  final String shopName;
  final Future<void> Function(String name) onShopNameChanged;
  final VoidCallback onLogout;
  final VoidCallback onUnauthorized;

  @override
  State<DashboardShell> createState() => _DashboardShellState();
}

class _DashboardShellState extends State<DashboardShell> {
  late final ApiClient _api;
  int _index = 0;

  @override
  void initState() {
    super.initState();
    _api = ApiClient(baseUrl: widget.baseUrl, token: widget.token);
  }

  @override
  Widget build(BuildContext context) {
    final pages = [
      DashboardPage(
        api: _api,
        shopName: widget.shopName,
        onUnauthorized: widget.onUnauthorized,
        onLogoutRequested: _confirmLogout,
      ),
      CustomersPage(api: _api, onUnauthorized: widget.onUnauthorized),
      HistoryPage(api: _api, onUnauthorized: widget.onUnauthorized),
      ReportsPage(api: _api, onUnauthorized: widget.onUnauthorized),
      SettingsPage(
        api: _api,
        onUnauthorized: widget.onUnauthorized,
        onShopNameChanged: widget.onShopNameChanged,
        onLogoutRequested: _confirmLogout,
      ),
    ];
    return Scaffold(
      body: IndexedStack(index: _index, children: pages),
      bottomNavigationBar: NavigationBar(
        selectedIndex: _index,
        onDestinationSelected: (i) => setState(() => _index = i),
        labelBehavior: NavigationDestinationLabelBehavior.alwaysShow,
        destinations: const [
          NavigationDestination(
            icon: Icon(Icons.devices_other_rounded),
            selectedIcon: Icon(Icons.sports_esports_rounded),
            label: 'الأجهزة',
          ),
          NavigationDestination(
            icon: Icon(Icons.people_alt_outlined),
            selectedIcon: Icon(Icons.people_alt_rounded),
            label: 'العملاء',
          ),
          NavigationDestination(
            icon: Icon(Icons.history_rounded),
            label: 'السجل',
          ),
          NavigationDestination(
            icon: Icon(Icons.bar_chart_rounded),
            label: 'التقارير',
          ),
          NavigationDestination(
            icon: Icon(Icons.settings_rounded),
            label: 'الإعدادات',
          ),
        ],
      ),
    );
  }

  Future<void> _confirmLogout() async {
    final ok = await showConfirmDialog(
      context,
      title: 'تسجيل الخروج؟',
      message: 'هتحتاج تكتب الرقم السري تاني عشان تدخل من الموبايل ده.',
      confirmLabel: 'خروج',
    );
    if (ok != true) return;
    try {
      await _api.logout();
    } catch (_) {
      // Ignore network errors on logout; local token is removed anyway.
    }
    widget.onLogout();
  }
}

// ---------------------------------------------------------------------------
// Dialogs & shared widgets
// ---------------------------------------------------------------------------
Future<bool> showConfirmDialog(
  BuildContext context, {
  required String title,
  required String message,
  String confirmLabel = 'تأكيد',
  bool destructive = false,
}) async {
  final result = await showDialog<bool>(
    context: context,
    builder: (ctx) {
      final scheme = Theme.of(ctx).colorScheme;
      return AlertDialog(
        title: Text(title),
        content: Text(message),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(ctx, false),
            child: const Text('إلغاء'),
          ),
          FilledButton(
            style: destructive
                ? FilledButton.styleFrom(backgroundColor: scheme.error)
                : null,
            onPressed: () => Navigator.pop(ctx, true),
            child: Text(confirmLabel),
          ),
        ],
      );
    },
  );
  return result == true;
}

Future<String?> showTextPrompt(
  BuildContext context, {
  required String title,
  String? initial,
  String? hint,
  int maxLength = 120,
  int maxLines = 1,
  String confirmLabel = 'تأكيد',
}) async {
  final controller = TextEditingController(text: initial ?? '');
  final result = await showDialog<String>(
    context: context,
    builder: (ctx) => AlertDialog(
      title: Text(title),
      content: TextField(
        controller: controller,
        autofocus: true,
        maxLength: maxLength,
        maxLines: maxLines,
        decoration: InputDecoration(hintText: hint),
      ),
      actions: [
        TextButton(
          onPressed: () => Navigator.pop(ctx),
          child: const Text('إلغاء'),
        ),
        FilledButton(
          onPressed: () => Navigator.pop(ctx, controller.text.trim()),
          child: Text(confirmLabel),
        ),
      ],
    ),
  );
  // Let the dialog's exit animation finish before disposing its controller.
  Timer(const Duration(milliseconds: 400), controller.dispose);
  return result;
}

Widget _sheetShell(BuildContext context, {required Widget child}) {
  final scheme = Theme.of(context).colorScheme;
  final bottomInset = MediaQuery.of(context).viewInsets.bottom;
  return Container(
    decoration: BoxDecoration(
      color: scheme.surface,
      borderRadius: const BorderRadius.vertical(top: Radius.circular(24)),
    ),
    padding: EdgeInsets.fromLTRB(20, 10, 20, 20 + bottomInset),
    child: SafeArea(
      top: false,
      child: SingleChildScrollView(
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Center(
              child: Container(
                width: 42,
                height: 5,
                margin: const EdgeInsets.only(bottom: 14),
                decoration: BoxDecoration(
                  color: scheme.outlineVariant,
                  borderRadius: BorderRadius.circular(4),
                ),
              ),
            ),
            child,
          ],
        ),
      ),
    ),
  );
}

Widget _inlineError(String message) {
  return Container(
    width: double.infinity,
    margin: const EdgeInsets.only(top: 10),
    padding: const EdgeInsets.all(10),
    decoration: BoxDecoration(
      color: Colors.red.shade50,
      borderRadius: BorderRadius.circular(12),
    ),
    child: Text(message, style: TextStyle(color: Colors.red.shade800)),
  );
}

// ---------------------------------------------------------------------------
// Dashboard
// ---------------------------------------------------------------------------
class DashboardPage extends StatefulWidget {
  const DashboardPage({
    super.key,
    required this.api,
    required this.shopName,
    required this.onUnauthorized,
    required this.onLogoutRequested,
  });

  final ApiClient api;
  final String shopName;
  final VoidCallback onUnauthorized;
  final VoidCallback onLogoutRequested;

  @override
  State<DashboardPage> createState() => _DashboardPageState();
}

class _DashboardPageState extends State<DashboardPage> {
  Map<String, dynamic>? _data;
  List<Map<String, dynamic>> _devices = [];
  Map<int, int> _remaining = {};
  bool _loading = true;
  bool _inFlight = false;
  String? _error;
  Timer? _pollTimer;
  Timer? _tickTimer;
  Map<int, bool> _lastOnline = {};
  Map<int, double> _knownSessionEnd = {};
  List<Map<String, dynamic>> _recentCustomers = [];

  @override
  void initState() {
    super.initState();
    _fetch();
    _pollTimer = Timer.periodic(
      const Duration(seconds: 4),
      (_) => _fetch(silent: true),
    );
    _tickTimer = Timer.periodic(const Duration(seconds: 1), (_) {
      if (!mounted || _remaining.isEmpty) return;
      setState(() {
        for (final key in _remaining.keys.toList()) {
          final value = _remaining[key] ?? 0;
          if (value > 0) _remaining[key] = value - 1;
        }
      });
    });
  }

  @override
  void dispose() {
    _pollTimer?.cancel();
    _tickTimer?.cancel();
    super.dispose();
  }

  Future<void> _fetch({bool silent = false}) async {
    if (_inFlight) return;
    _inFlight = true;
    try {
      final data = await widget.api.overview();
      if (!mounted) return;
      final devices = _asMapList(data['devices']);
      final remaining = <int, int>{};
      final onlineNow = <int, bool>{};
      final endsNow = <int, double>{};
      final names = <int, String>{};
      for (final device in devices) {
        final id = _toInt(device['id']);
        names[id] = device['name']?.toString() ?? 'PS4';
        onlineNow[id] = device['online'] == true;
        final session = device['session'];
        if (session is Map) {
          remaining[id] = _toInt(session['remaining_seconds']);
          final endAt = _toDouble(session['end_at']);
          if (endAt > 0) endsNow[id] = endAt;
        }
      }
      _handleNotifications(names, onlineNow, endsNow);
      setState(() {
        _data = data;
        _devices = devices;
        _remaining = remaining;
        _recentCustomers = _asMapList(data['recent_customers']);
        _lastOnline = onlineNow;
        _knownSessionEnd = endsNow;
        _error = null;
        _loading = false;
      });
    } on ApiException catch (e) {
      if (!mounted) return;
      if (e.statusCode == 401) {
        widget.onUnauthorized();
        return;
      }
      if (!silent || _data == null) {
        setState(() {
          _error = e.message;
          _loading = false;
        });
      }
    } catch (_) {
      if (!mounted) return;
      if (!silent || _data == null) {
        setState(() {
          _error = 'تعذر تحميل البيانات — جرّب تحديث الصفحة';
          _loading = false;
        });
      }
    } finally {
      _inFlight = false;
    }
  }

  void _handleNotifications(
    Map<int, String> names,
    Map<int, bool> onlineNow,
    Map<int, double> endsNow,
  ) {
    final enabled = AppSettings.notifications.value;
    final hadState = _lastOnline.isNotEmpty || _knownSessionEnd.isNotEmpty;
    if (enabled && _lastOnline.isNotEmpty) {
      for (final entry in onlineNow.entries) {
        final was = _lastOnline[entry.key];
        if (was == true && entry.value == false) {
          NotifyService.instance.showNow(
            4000 + (entry.key % 1000),
            'الجهاز فصل',
            '${names[entry.key] ?? 'PS4'} مش متصل بالسيرفر دلوقتي',
          );
        }
      }
    }
    if (enabled && hadState) {
      for (final id in _knownSessionEnd.keys) {
        if (!endsNow.containsKey(id)) {
          NotifyService.instance.showNow(
            3000 + (id % 1000),
            'انتهت الجلسة',
            'الجلسة على ${names[id] ?? 'PS4'} خلصت',
          );
        }
      }
    }
    for (final entry in endsNow.entries) {
      final id = entry.key;
      final endAt = entry.value;
      final prev = _knownSessionEnd[id];
      if (prev == null || (prev - endAt).abs() > 1.0) {
        final name = names[id] ?? 'PS4';
        final end = DateTime.fromMillisecondsSinceEpoch((endAt * 1000).round());
        final warn = end.subtract(const Duration(minutes: 5));
        NotifyService.instance.cancel(1000 + (id % 1000));
        NotifyService.instance.cancel(2000 + (id % 1000));
        if (warn.isAfter(DateTime.now())) {
          NotifyService.instance.scheduleAt(
            1000 + (id % 1000),
            warn,
            'فاضل 5 دقايق',
            'جلسة $name هتخلص بعد 5 دقايق',
          );
        }
        NotifyService.instance.scheduleAt(
          2000 + (id % 1000),
          end.add(const Duration(seconds: 2)),
          'خلص وقت الجلسة',
          'جلسة $name خلصت',
        );
      }
    }
    for (final id in _knownSessionEnd.keys) {
      if (!endsNow.containsKey(id)) {
        NotifyService.instance.cancel(1000 + (id % 1000));
        NotifyService.instance.cancel(2000 + (id % 1000));
      }
    }
  }

  Map<String, dynamic> get _settings => _asMap(_data?['settings']);

  Map<String, dynamic> get _totals => _asMap(_data?['totals']);

  double get _hourlyRate => _toDouble(_settings['hourly_rate'], 10);

  String get _currency => _settings['currency']?.toString() ?? 'ج.م';

  Future<void> _reloadAfterAction(String successMessage) async {
    await _fetch();
    if (!mounted) return;
    _showSnack(context, successMessage);
  }

  Future<void> _openStartSheet(Map<String, dynamic> device) async {
    final lastRaw = device['last_session'];
    final lastSession =
        lastRaw is Map ? Map<String, dynamic>.from(lastRaw) : null;
    final ok = await showModalBottomSheet<bool>(
      context: context,
      isScrollControlled: true,
      backgroundColor: Colors.transparent,
      builder: (_) => StartSessionSheet(
        api: widget.api,
        deviceId: _toInt(device['id']),
        deviceName: device['name']?.toString() ?? 'PS4',
        hourlyRate: _hourlyRate,
        currency: _currency,
        onUnauthorized: widget.onUnauthorized,
        lastSession: lastSession,
        recentCustomers: _recentCustomers,
      ),
    );
    if (ok == true) await _reloadAfterAction('تم بدء الجلسة');
  }

  Future<void> _quickStart(Map<String, dynamic> device, int minutes) async {
    final id = _toInt(device['id']);
    final name = device['name']?.toString() ?? 'PS4';
    try {
      await widget.api.startSession(id, minutes);
      await _reloadAfterAction('بدأت جلسة ${formatMinutes(minutes)} على $name');
    } on ApiException catch (e) {
      if (!mounted) return;
      if (e.statusCode == 401) {
        widget.onUnauthorized();
        return;
      }
      _showSnack(context, e.message, error: true);
    } catch (_) {
      if (mounted) _showSnack(context, 'تعذر بدء الجلسة — جرّب تاني', error: true);
    }
  }

  Future<void> _quickExtend(Map<String, dynamic> device) async {
    final session = _asMap(device['session']);
    final sid = _toInt(session['id']);
    final name = device['name']?.toString() ?? 'PS4';
    if (sid <= 0) return;
    try {
      await widget.api.extendSession(sid, 15);
      await _reloadAfterAction('تمت إضافة 15 دقيقة على $name');
    } on ApiException catch (e) {
      if (!mounted) return;
      if (e.statusCode == 401) {
        widget.onUnauthorized();
        return;
      }
      _showSnack(context, e.message, error: true);
    } catch (_) {
      if (mounted) _showSnack(context, 'تعذر تمديد الوقت — جرّب تاني', error: true);
    }
  }

  Future<void> _sendQuickMessage(Map<String, dynamic> device, String text) async {
    final id = _toInt(device['id']);
    final name = device['name']?.toString() ?? 'PS4';
    try {
      await widget.api.deviceCommand(id, 'message', text: text);
      if (mounted) _showSnack(context, 'تم إرسال التنبيه لـ $name');
    } on ApiException catch (e) {
      if (!mounted) return;
      if (e.statusCode == 401) {
        widget.onUnauthorized();
        return;
      }
      _showSnack(context, e.message, error: true);
    } catch (_) {
      if (mounted) _showSnack(context, 'تعذر إرسال التنبيه — جرّب تاني', error: true);
    }
  }

  Future<void> _quickCloseGame(Map<String, dynamic> device) async {
    final id = _toInt(device['id']);
    final name = device['name']?.toString() ?? 'PS4';
    final ok = await showConfirmDialog(
      context,
      title: 'قفل اللعبة على $name؟',
      message: 'هيتم قفل اللعبة المفتوحة دلوقتي من غير إنهاء الجلسة أو المؤقت.',
      confirmLabel: 'قفل اللعبة',
      destructive: true,
    );
    if (ok != true) return;
    try {
      await widget.api.deviceCommand(id, 'close_game');
      if (mounted) _showSnack(context, 'تم إرسال أمر قفل اللعبة');
    } on ApiException catch (e) {
      if (!mounted) return;
      if (e.statusCode == 401) {
        widget.onUnauthorized();
        return;
      }
      _showSnack(context, e.message, error: true);
    } catch (_) {
      if (mounted) _showSnack(context, 'تعذر إرسال الأمر — جرّب تاني', error: true);
    }
  }

  Future<void> _openExtendSheet(Map<String, dynamic> device) async {
    final session = _asMap(device['session']);
    final ok = await showModalBottomSheet<bool>(
      context: context,
      isScrollControlled: true,
      backgroundColor: Colors.transparent,
      builder: (_) => ExtendSessionSheet(
        api: widget.api,
        sessionId: _toInt(session['id']),
        deviceName: device['name']?.toString() ?? 'PS4',
        hourlyRate: _toDouble(session['rate'], _hourlyRate),
        currency: _currency,
        onUnauthorized: widget.onUnauthorized,
      ),
    );
    if (ok == true) await _reloadAfterAction('تم تمديد الوقت');
  }

  Future<void> _openStopDialog(Map<String, dynamic> device) async {
    final session = _asMap(device['session']);
    final ok = await showDialog<bool>(
      context: context,
      builder: (_) => StopSessionDialog(
        api: widget.api,
        sessionId: _toInt(session['id']),
        deviceName: device['name']?.toString() ?? 'PS4',
        amount: _toDouble(session['amount']),
        currency: _currency,
        onUnauthorized: widget.onUnauthorized,
      ),
    );
    if (ok == true) await _reloadAfterAction('تم إنهاء الجلسة');
  }

  Future<void> _handleDeviceMenu(Map<String, dynamic> device, String action) async {
    final id = _toInt(device['id']);
    final name = device['name']?.toString() ?? 'PS4';
    try {
      if (action == 'message') {
        final text = await showTextPrompt(
          context,
          title: 'رسالة للاعب على $name',
          hint: 'مثال: فاضل 5 دقايق',
          maxLength: 200,
          confirmLabel: 'إرسال',
        );
        if (text == null) return;
        if (text.isEmpty) {
          _showSnack(context, 'اكتب نص الرسالة', error: true);
          return;
        }
        await widget.api.deviceCommand(id, 'message', text: text);
        _showSnack(context, 'تم إرسال الرسالة');
      } else if (action == 'rename') {
        final newName = await showTextPrompt(
          context,
          title: 'إعادة تسمية الجهاز',
          initial: name,
          maxLength: 40,
        );
        if (newName == null) return;
        if (newName.isEmpty) {
          _showSnack(context, 'اكتب اسم الجهاز', error: true);
          return;
        }
        await widget.api.renameDevice(id, newName);
        await _fetch();
        _showSnack(context, 'تم تغيير الاسم');
      } else if (action == 'rest_mode' || action == 'turn_off') {
        final isOff = action == 'turn_off';
        final ok = await showConfirmDialog(
          context,
          title: isOff ? 'إطفاء $name؟' : 'وضع الراحة لـ $name؟',
          message: isOff
              ? 'هيتم إرسال أمر إطفاء الجهاز فورًا. تأكد إن مفيش حد لسه بيسجل أو بيحفظ.'
              : 'هيتم إرسال أمر وضع الراحة فورًا.',
          confirmLabel: isOff ? 'إطفاء' : 'وضع الراحة',
          destructive: isOff,
        );
        if (ok != true) return;
        await widget.api.deviceCommand(id, 'action', action: action);
        _showSnack(context, 'تم إرسال الأمر — هيتم التنفيذ خلال ثواني');
      }
    } on ApiException catch (e) {
      if (!mounted) return;
      if (e.statusCode == 401) {
        widget.onUnauthorized();
        return;
      }
      _showSnack(context, e.message, error: true);
    } catch (_) {
      if (mounted) _showSnack(context, 'حصل خطأ — جرّب تاني', error: true);
    }
  }

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    return Scaffold(
      appBar: AppBar(
        title: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Text(widget.shopName),
            Text(
              '${_devices.length} أجهزة PS4',
              style: TextStyle(
                fontSize: 12,
                fontWeight: FontWeight.w500,
                color: scheme.onSurfaceVariant,
              ),
            ),
          ],
        ),
        actions: [
          IconButton(
            tooltip: 'تحديث',
            onPressed: () => _fetch(),
            icon: const Icon(Icons.refresh_rounded),
          ),
          IconButton(
            tooltip: 'تسجيل الخروج',
            onPressed: widget.onLogoutRequested,
            icon: const Icon(Icons.logout_rounded),
          ),
        ],
      ),
      body: _buildBody(),
    );
  }

  Widget _buildBody() {
    if (_loading) {
      return const Center(child: CircularProgressIndicator());
    }
    if (_data == null) {
      return Center(
        child: Padding(
          padding: const EdgeInsets.all(24),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              const Icon(Icons.cloud_off_rounded, size: 56, color: Colors.grey),
              const SizedBox(height: 12),
              Text(
                _error ?? 'تعذر تحميل البيانات',
                textAlign: TextAlign.center,
              ),
              const SizedBox(height: 14),
              FilledButton.icon(
                onPressed: () => _fetch(),
                icon: const Icon(Icons.refresh_rounded),
                label: const Text('إعادة المحاولة'),
              ),
            ],
          ),
        ),
      );
    }

    final scheme = Theme.of(context).colorScheme;
    final totals = _totals;
    final currency = _currency;
    final devices = _devices;
    final today = _toDouble(totals['today']);
    final week = _toDouble(totals['week']);
    final month = _toDouble(totals['month']);
    final todayMinutes = _toDouble(totals['today_minutes']);
    final weekMinutes = _toDouble(totals['week_minutes']);
    final monthMinutes = _toDouble(totals['month_minutes']);
    final activeAmount = _toDouble(totals['active_amount']);
    final onlineCount = _toInt(totals['online_devices']);
    final activeCount = _toInt(totals['active_count']);

    return RefreshIndicator(
      onRefresh: () => _fetch(),
      child: ListView(
        physics: const AlwaysScrollableScrollPhysics(),
        padding: const EdgeInsets.fromLTRB(16, 4, 16, 24),
        children: [
          if (_error != null)
            Container(
              margin: const EdgeInsets.only(bottom: 10),
              padding: const EdgeInsets.all(10),
              decoration: BoxDecoration(
                color: Colors.orange.shade50,
                borderRadius: BorderRadius.circular(12),
              ),
              child: Text(
                '${_error!} — البيانات المعروضة آخر تحديث ناجح.',
                style: TextStyle(color: Colors.orange.shade900, fontSize: 12.5),
              ),
            ),
          LayoutBuilder(
            builder: (context, constraints) {
              final width = (constraints.maxWidth - 10) / 2;
              return Wrap(
                spacing: 10,
                runSpacing: 10,
                children: [
                  SizedBox(
                    width: width,
                    child: _MetricCard(
                      icon: Icons.today_rounded,
                      title: 'دخل اليوم',
                      value: '${money(today)} $currency',
                      subtitle:
                          '${_toInt(totals['today_sessions'])} جلسة • ${formatHours(todayMinutes)}',
                    ),
                  ),
                  SizedBox(
                    width: width,
                    child: _MetricCard(
                      icon: Icons.date_range_rounded,
                      title: 'دخل آخر 7 أيام',
                      value: '${money(week)} $currency',
                      subtitle:
                          '${_toInt(totals['week_sessions'])} جلسة • ${formatHours(weekMinutes)}',
                    ),
                  ),
                  SizedBox(
                    width: width,
                    child: _MetricCard(
                      icon: Icons.calendar_month_rounded,
                      title: 'دخل الشهر',
                      value: '${money(month)} $currency',
                      subtitle:
                          '${_toInt(totals['month_sessions'])} جلسة • ${formatHours(monthMinutes)}',
                    ),
                  ),
                  SizedBox(
                    width: width,
                    child: _MetricCard(
                      icon: Icons.hourglass_bottom_rounded,
                      title: 'وقت اللعب اليوم',
                      value: formatHours(todayMinutes),
                      subtitle: 'إجمالي وقت الجلسات المنتهية',
                    ),
                  ),
                  SizedBox(
                    width: width,
                    child: _MetricCard(
                      icon: Icons.timer_rounded,
                      title: 'جلسات شغالة',
                      value: '$activeCount',
                      subtitle: 'محصّل ${money(activeAmount)} $currency',
                      accent: activeCount > 0 ? Colors.green.shade700 : null,
                    ),
                  ),
                  SizedBox(
                    width: width,
                    child: _MetricCard(
                      icon: Icons.wifi_rounded,
                      title: 'أجهزة متصلة',
                      value: '$onlineCount / ${_toInt(totals['total_devices'])}',
                      subtitle: 'تحديث تلقائي كل 4 ثوانٍ',
                      accent: onlineCount > 0 ? scheme.primary : Colors.grey,
                    ),
                  ),
                ],
              );
            },
          ),
          const SizedBox(height: 18),
          Row(
            children: [
              Text(
                'أجهزة البلايستيشن',
                style: TextStyle(
                  fontSize: 17,
                  fontWeight: FontWeight.w800,
                  color: scheme.onSurface,
                ),
              ),
              const Spacer(),
              if (_inFlight)
                const SizedBox(
                  width: 16,
                  height: 16,
                  child: CircularProgressIndicator(strokeWidth: 2),
                ),
            ],
          ),
          const SizedBox(height: 8),
          if (devices.isEmpty)
            Card(
              elevation: 0,
              shape: RoundedRectangleBorder(
                borderRadius: BorderRadius.circular(18),
                side: BorderSide(color: scheme.outlineVariant),
              ),
              child: Padding(
                padding: const EdgeInsets.all(22),
                child: Column(
                  children: [
                    Icon(Icons.videogame_asset_off_rounded,
                        size: 42, color: scheme.onSurfaceVariant),
                    const SizedBox(height: 10),
                    const Text(
                      'مفيش أجهزة متسجلة لسه',
                      style: TextStyle(fontWeight: FontWeight.w800, fontSize: 16),
                    ),
                    const SizedBox(height: 6),
                    Text(
                      'شغّل بيلود Playtime Guard على البلايستيشن واضبط ملف remote.json، والجهاز هيظهر هنا خلال ثواني.',
                      textAlign: TextAlign.center,
                      style: TextStyle(color: scheme.onSurfaceVariant),
                    ),
                  ],
                ),
              ),
            )
          else
            ...devices.map(
              (device) => Padding(
                padding: const EdgeInsets.only(bottom: 12),
                child: _DeviceCard(
                  device: device,
                  remainingSeconds: _remaining[_toInt(device['id'])] ??
                      _toInt(_asMap(device['session'])['remaining_seconds']),
                  currency: currency,
                  onStart: () => _openStartSheet(device),
                  onExtend: () => _openExtendSheet(device),
                  onStop: () => _openStopDialog(device),
                  onMenuAction: (action) => _handleDeviceMenu(device, action),
                  onQuickStart: (minutes) => _quickStart(device, minutes),
                  onQuickExtend: () => _quickExtend(device),
                  onQuickMessage: (text) => _sendQuickMessage(device, text),
                  onCloseGame: () => _quickCloseGame(device),
                ),
              ),
            ),
        ],
      ),
    );
  }
}

class _MetricCard extends StatelessWidget {
  const _MetricCard({
    required this.icon,
    required this.title,
    required this.value,
    required this.subtitle,
    this.accent,
  });

  final IconData icon;
  final String title;
  final String value;
  final String subtitle;
  final Color? accent;

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    final color = accent ?? scheme.primary;
    return Container(
      padding: const EdgeInsets.all(14),
      decoration: BoxDecoration(
        color: scheme.surfaceContainerLowest,
        borderRadius: BorderRadius.circular(18),
        border: Border.all(color: scheme.outlineVariant.withOpacity(0.6)),
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              Icon(icon, size: 18, color: color),
              const SizedBox(width: 6),
              Expanded(
                child: Text(
                  title,
                  style: TextStyle(
                    fontSize: 12.5,
                    color: scheme.onSurfaceVariant,
                    fontWeight: FontWeight.w600,
                  ),
                ),
              ),
            ],
          ),
          const SizedBox(height: 8),
          Text(
            value,
            style: TextStyle(
              fontSize: 18,
              fontWeight: FontWeight.w900,
              color: scheme.onSurface,
            ),
          ),
          const SizedBox(height: 4),
          Text(
            subtitle,
            maxLines: 1,
            overflow: TextOverflow.ellipsis,
            style: TextStyle(fontSize: 11.5, color: scheme.onSurfaceVariant),
          ),
        ],
      ),
    );
  }
}

class _DeviceCard extends StatelessWidget {
  const _DeviceCard({
    required this.device,
    required this.remainingSeconds,
    required this.currency,
    required this.onStart,
    required this.onExtend,
    required this.onStop,
    required this.onMenuAction,
    required this.onQuickStart,
    required this.onQuickExtend,
    required this.onQuickMessage,
    required this.onCloseGame,
  });

  final Map<String, dynamic> device;
  final int remainingSeconds;
  final String currency;
  final VoidCallback onStart;
  final VoidCallback onExtend;
  final VoidCallback onStop;
  final ValueChanged<String> onMenuAction;
  final ValueChanged<int> onQuickStart;
  final VoidCallback onQuickExtend;
  final ValueChanged<String> onQuickMessage;
  final VoidCallback onCloseGame;

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    final online = device['online'] == true;
    final sessionRaw = device['session'];
    final session = sessionRaw is Map ? Map<String, dynamic>.from(sessionRaw) : null;
    final name = device['name']?.toString() ?? 'PS4';
    final state = device['ps_state']?.toString() ?? 'idle';
    final gameRunning = device['game_running'] == true;
    final customer = session?['customer_name']?.toString() ?? '';
    final lastError = device['last_error']?.toString() ?? '';

    final statusText = online
        ? (session != null
            ? 'جلسة شغالة${customer.isNotEmpty ? ' — $customer' : ''}'
            : 'متصل — ${stateLabel(state)}${gameRunning ? ' — لعبة مفتوحة' : ''}')
        : 'غير متصل بالسيرفر';

    return Card(
      elevation: 0,
      margin: EdgeInsets.zero,
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(20),
        side: BorderSide(
          color: online
              ? (session != null
                  ? scheme.primary.withOpacity(0.45)
                  : scheme.outlineVariant)
              : Colors.grey.shade300,
        ),
      ),
      child: Padding(
        padding: const EdgeInsets.all(14),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Row(
              children: [
                CircleAvatar(
                  radius: 22,
                  backgroundColor: (online ? scheme.primary : Colors.grey)
                      .withOpacity(0.12),
                  child: Icon(
                    Icons.sports_esports_rounded,
                    color: online ? scheme.primary : Colors.grey,
                  ),
                ),
                const SizedBox(width: 10),
                Expanded(
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      Text(
                        name,
                        style: const TextStyle(
                          fontSize: 16.5,
                          fontWeight: FontWeight.w800,
                        ),
                      ),
                      const SizedBox(height: 2),
                      Text(
                        statusText,
                        maxLines: 1,
                        overflow: TextOverflow.ellipsis,
                        style: TextStyle(
                          fontSize: 12.5,
                          color: online
                              ? scheme.onSurfaceVariant
                              : Colors.grey.shade600,
                        ),
                      ),
                    ],
                  ),
                ),
                Container(
                  padding:
                      const EdgeInsets.symmetric(horizontal: 8, vertical: 4),
                  decoration: BoxDecoration(
                    color: (online ? Colors.green : Colors.grey).withOpacity(0.12),
                    borderRadius: BorderRadius.circular(20),
                  ),
                  child: Row(
                    mainAxisSize: MainAxisSize.min,
                    children: [
                      Container(
                        width: 7,
                        height: 7,
                        decoration: BoxDecoration(
                          shape: BoxShape.circle,
                          color: online ? Colors.green.shade600 : Colors.grey,
                        ),
                      ),
                      const SizedBox(width: 4),
                      Text(
                        online ? 'متصل' : 'غير متصل',
                        style: TextStyle(
                          fontSize: 11,
                          fontWeight: FontWeight.w700,
                          color: online
                              ? Colors.green.shade800
                              : Colors.grey.shade700,
                        ),
                      ),
                    ],
                  ),
                ),
                if (online)
                  PopupMenuButton<String>(
                    tooltip: 'أوامر الجهاز',
                    onSelected: onMenuAction,
                    itemBuilder: (_) => const [
                      PopupMenuItem(
                        value: 'message',
                        child: ListTile(
                          dense: true,
                          contentPadding: EdgeInsets.zero,
                          leading: Icon(Icons.message_rounded),
                          title: Text('إرسال رسالة'),
                        ),
                      ),
                      PopupMenuItem(
                        value: 'rename',
                        child: ListTile(
                          dense: true,
                          contentPadding: EdgeInsets.zero,
                          leading: Icon(Icons.edit_rounded),
                          title: Text('إعادة تسمية'),
                        ),
                      ),
                      PopupMenuItem(
                        value: 'rest_mode',
                        child: ListTile(
                          dense: true,
                          contentPadding: EdgeInsets.zero,
                          leading: Icon(Icons.bedtime_rounded),
                          title: Text('وضع الراحة'),
                        ),
                      ),
                      PopupMenuItem(
                        value: 'turn_off',
                        child: ListTile(
                          dense: true,
                          contentPadding: EdgeInsets.zero,
                          leading: Icon(Icons.power_settings_new_rounded),
                          title: Text('إطفاء الجهاز'),
                        ),
                      ),
                    ],
                  )
                else
                  const SizedBox(width: 6),
              ],
            ),
            if (lastError.isNotEmpty) ...[
              const SizedBox(height: 8),
              Container(
                padding: const EdgeInsets.all(8),
                decoration: BoxDecoration(
                  color: Colors.orange.shade50,
                  borderRadius: BorderRadius.circular(10),
                ),
                child: Row(
                  children: [
                    Icon(Icons.warning_amber_rounded,
                        size: 16, color: Colors.orange.shade900),
                    const SizedBox(width: 6),
                    Expanded(
                      child: Text(
                        lastError,
                        style: TextStyle(
                          fontSize: 11.5,
                          color: Colors.orange.shade900,
                        ),
                        maxLines: 2,
                        overflow: TextOverflow.ellipsis,
                      ),
                    ),
                  ],
                ),
              ),
            ],
            if (session != null) ...[
              const SizedBox(height: 12),
              Container(
                padding: const EdgeInsets.all(12),
                decoration: BoxDecoration(
                  color: scheme.primaryContainer.withOpacity(0.35),
                  borderRadius: BorderRadius.circular(16),
                ),
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.stretch,
                  children: [
                    Row(
                      children: [
                        Text(
                          'الوقت المتبقي',
                          style: TextStyle(
                            fontSize: 12.5,
                            fontWeight: FontWeight.w700,
                            color: scheme.onSurfaceVariant,
                          ),
                        ),
                        const Spacer(),
                        Icon(Icons.payments_rounded,
                            size: 16, color: scheme.primary),
                        const SizedBox(width: 4),
                        Text(
                          '${money(_toDouble(session['amount']))} $currency',
                          style: TextStyle(
                            fontWeight: FontWeight.w800,
                            color: scheme.primary,
                          ),
                        ),
                      ],
                    ),
                    const SizedBox(height: 2),
                    Align(
                      alignment: Alignment.centerRight,
                      child: Text(
                        formatClock(remainingSeconds),
                        textDirection: TextDirection.ltr,
                        style: TextStyle(
                          fontSize: 34,
                          fontWeight: FontWeight.w900,
                          color: scheme.primary,
                          letterSpacing: 1.2,
                        ),
                      ),
                    ),
                    const SizedBox(height: 2),
                    Row(
                      children: [
                        Text(
                          'المدة الأصلية: ${formatMinutes(_toInt(session['duration_min']))}',
                          style: TextStyle(
                            fontSize: 11.5,
                            color: scheme.onSurfaceVariant,
                          ),
                        ),
                        const Spacer(),
                        Text(
                          '${money(_toDouble(session['rate']))} $currency / ساعة',
                          style: TextStyle(
                            fontSize: 11.5,
                            color: scheme.onSurfaceVariant,
                          ),
                        ),
                      ],
                    ),
                    if (remainingSeconds <= 0) ...[
                      const SizedBox(height: 6),
                      Text(
                        online
                            ? 'الوقت خلص — البلايستيشن جاري إنهاء الجلسة وإبلاغ السيرفر...'
                            : 'الوقت خلص على السيرفر — في انتظار عودة الجهاز للتأكيد.',
                        style: TextStyle(
                          fontSize: 12,
                          fontWeight: FontWeight.w700,
                          color: Colors.orange.shade800,
                        ),
                      ),
                    ],
                    const SizedBox(height: 10),
                    Row(
                      children: [
                        Expanded(
                          child: FilledButton.icon(
                            onPressed: online ? onExtend : null,
                            icon: const Icon(Icons.more_time_rounded, size: 19),
                            label: const Text('تمديد الوقت'),
                          ),
                        ),
                        const SizedBox(width: 8),
                        Expanded(
                          child: OutlinedButton.icon(
                            onPressed: onStop,
                            icon: const Icon(Icons.stop_circle_outlined, size: 19),
                            label: const Text('إنهاء الجلسة'),
                          ),
                        ),
                      ],
                    ),
                    const SizedBox(height: 8),
                    Wrap(
                      spacing: 8,
                      runSpacing: 6,
                      children: [
                        ActionChip(
                          avatar: const Icon(Icons.more_time_rounded, size: 16),
                          label: const Text('+15 دقيقة'),
                          onPressed: online ? onQuickExtend : null,
                        ),
                        ActionChip(
                          avatar: const Icon(Icons.notifications_active_rounded,
                              size: 16),
                          label: const Text('فاضل 5 دقايق'),
                          tooltip: 'إرسال تنبيه للاعب على الشاشة',
                          onPressed: online
                              ? () => onQuickMessage('فاضل 5 دقائق على انتهاء وقتك')
                              : null,
                        ),
                        ActionChip(
                          avatar: const Icon(Icons.alarm_rounded, size: 16),
                          label: const Text('الوقت خلص'),
                          tooltip: 'إرسال تنبيه انتهاء الوقت للاعب',
                          onPressed: online
                              ? () => onQuickMessage('انتهى وقتك — برجاء تجهيز نفسك')
                              : null,
                        ),
                        ActionChip(
                          avatar: const Icon(Icons.stop_circle_outlined, size: 16),
                          label: const Text('قفل اللعبة'),
                          onPressed: online ? onCloseGame : null,
                        ),
                      ],
                    ),
                  ],
                ),
              ),
            ] else ...[
              const SizedBox(height: 12),
              FilledButton.icon(
                onPressed: online ? onStart : null,
                icon: const Icon(Icons.play_arrow_rounded),
                label: Text(online ? 'بدء جلسة جديدة' : 'الجهاز غير متصل'),
              ),
              if (online) ...[
                const SizedBox(height: 10),
                Text(
                  'بدء سريع بضغطة واحدة',
                  style: TextStyle(
                    fontSize: 12,
                    fontWeight: FontWeight.w700,
                    color: scheme.onSurfaceVariant,
                  ),
                ),
                const SizedBox(height: 6),
                Wrap(
                  spacing: 8,
                  runSpacing: 6,
                  children: [
                    for (final minutes in const [30, 60, 120, 180])
                      ActionChip(
                        avatar: const Icon(Icons.play_arrow_rounded, size: 16),
                        label: Text(formatMinutes(minutes)),
                        onPressed: () => onQuickStart(minutes),
                      ),
                  ],
                ),
                const SizedBox(height: 8),
                Wrap(
                  spacing: 8,
                  runSpacing: 6,
                  children: [
                    ActionChip(
                      avatar: const Icon(Icons.message_rounded, size: 16),
                      label: const Text('رسالة للاعب'),
                      onPressed: () => onMenuAction('message'),
                    ),
                    ActionChip(
                      avatar: const Icon(Icons.stop_circle_outlined, size: 16),
                      label: const Text('قفل اللعبة دلوقتي'),
                      onPressed: onCloseGame,
                    ),
                  ],
                ),
              ],
            ],
          ],
        ),
      ),
    );
  }
}

// ---------------------------------------------------------------------------
// Start / extend sheets & stop dialog
// ---------------------------------------------------------------------------
class StartSessionSheet extends StatefulWidget {
  const StartSessionSheet({
    super.key,
    required this.api,
    required this.deviceId,
    required this.deviceName,
    required this.hourlyRate,
    required this.currency,
    required this.onUnauthorized,
    this.lastSession,
    this.recentCustomers = const [],
  });

  final ApiClient api;
  final int deviceId;
  final String deviceName;
  final double hourlyRate;
  final String currency;
  final VoidCallback onUnauthorized;
  final Map<String, dynamic>? lastSession;
  final List<Map<String, dynamic>> recentCustomers;

  @override
  State<StartSessionSheet> createState() => _StartSessionSheetState();
}

class _StartSessionSheetState extends State<StartSessionSheet> {
  static const _presets = [30, 60, 90, 120];
  int? _selectedPreset = 30;
  final TextEditingController _customController = TextEditingController();
  final TextEditingController _customerController = TextEditingController();
  final TextEditingController _phoneController = TextEditingController();
  bool _busy = false;
  String? _error;

  @override
  void dispose() {
    _customController.dispose();
    _customerController.dispose();
    _phoneController.dispose();
    super.dispose();
  }

  void _applyLastSession() {
    final last = widget.lastSession;
    if (last == null) return;
    final minutes = _toInt(last['duration_min']);
    setState(() {
      if (_presets.contains(minutes)) {
        _selectedPreset = minutes;
        _customController.clear();
      } else if (minutes >= 1 && minutes <= 720) {
        _selectedPreset = null;
        _customController.text = '$minutes';
      }
      _customerController.text = last['customer_name']?.toString() ?? '';
      _phoneController.text = last['customer_phone']?.toString() ?? '';
      _error = null;
    });
  }

  int get _minutes {
    final custom = _customController.text.trim();
    if (custom.isNotEmpty) return int.tryParse(custom) ?? 0;
    return _selectedPreset ?? 0;
  }

  double get _cost => _minutes <= 0 ? 0 : (_minutes / 60.0) * widget.hourlyRate;

  Future<void> _submit() async {
    final minutes = _minutes;
    if (minutes < 1 || minutes > 720) {
      setState(() => _error = 'المدة لازم تكون من 1 لـ 720 دقيقة (12 ساعة)');
      return;
    }
    setState(() {
      _busy = true;
      _error = null;
    });
    try {
      await widget.api.startSession(
        widget.deviceId,
        minutes,
        customerName: _customerController.text.trim(),
        customerPhone: _phoneController.text.trim(),
      );
      if (!mounted) return;
      Navigator.pop(context, true);
    } on ApiException catch (e) {
      if (!mounted) return;
      if (e.statusCode == 401) {
        Navigator.pop(context, false);
        widget.onUnauthorized();
        return;
      }
      setState(() {
        _busy = false;
        _error = e.message;
      });
    } catch (_) {
      if (!mounted) return;
      setState(() {
        _busy = false;
        _error = 'تعذر بدء الجلسة — جرّب تاني';
      });
    }
  }

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    return _sheetShell(
      context,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          const Text(
            'بدء جلسة جديدة',
            style: TextStyle(fontSize: 20, fontWeight: FontWeight.w900),
          ),
          const SizedBox(height: 2),
          Text(
            widget.deviceName,
            style: TextStyle(color: scheme.onSurfaceVariant),
          ),
          const SizedBox(height: 16),
          if (widget.lastSession != null || widget.recentCustomers.isNotEmpty) ...[
            Text(
              'اختصارات سريعة',
              style: TextStyle(
                fontWeight: FontWeight.w700,
                color: scheme.onSurfaceVariant,
              ),
            ),
            const SizedBox(height: 8),
            Wrap(
              spacing: 8,
              runSpacing: 8,
              children: [
                if (widget.lastSession != null)
                  ActionChip(
                    avatar: const Icon(Icons.replay_rounded, size: 16),
                    label: Text(
                      'نفس آخر جلسة (${formatMinutes(_toInt(widget.lastSession!['duration_min']))})',
                    ),
                    onPressed: _busy ? null : _applyLastSession,
                  ),
                for (final c in widget.recentCustomers)
                  ActionChip(
                    avatar: const Icon(Icons.person_rounded, size: 16),
                    label: Text(c['name']?.toString() ?? ''),
                    onPressed: _busy
                        ? null
                        : () => setState(() {
                              _customerController.text =
                                  c['name']?.toString() ?? '';
                              final phone = c['phone']?.toString() ?? '';
                              if (phone.isNotEmpty) {
                                _phoneController.text = phone;
                              }
                              _error = null;
                            }),
                  ),
              ],
            ),
            const SizedBox(height: 14),
          ],
          Text(
            'اختار المدة',
            style: TextStyle(
              fontWeight: FontWeight.w700,
              color: scheme.onSurfaceVariant,
            ),
          ),
          const SizedBox(height: 8),
          Wrap(
            spacing: 8,
            runSpacing: 8,
            children: _presets.map((minutes) {
              final selected = _customController.text.trim().isEmpty &&
                  _selectedPreset == minutes;
              return ChoiceChip(
                label: Text(formatMinutes(minutes)),
                selected: selected,
                onSelected: _busy
                    ? null
                    : (_) => setState(() {
                          _selectedPreset = minutes;
                          _customController.clear();
                          _error = null;
                        }),
              );
            }).toList(),
          ),
          const SizedBox(height: 12),
          TextField(
            controller: _customController,
            enabled: !_busy,
            keyboardType: TextInputType.number,
            inputFormatters: [FilteringTextInputFormatter.digitsOnly],
            maxLength: 3,
            onChanged: (_) => setState(() {
              _selectedPreset = null;
              _error = null;
            }),
            decoration: const InputDecoration(
              labelText: 'أو مدة مخصصة',
              hintText: 'مثال: 45',
              suffixText: 'دقيقة',
              counterText: '',
              prefixIcon: Icon(Icons.edit_calendar_rounded),
            ),
          ),
          const SizedBox(height: 12),
          TextField(
            controller: _customerController,
            enabled: !_busy,
            maxLength: 60,
            decoration: const InputDecoration(
              labelText: 'اسم العميل (اختياري)',
              counterText: '',
              prefixIcon: Icon(Icons.person_rounded),
            ),
          ),
          const SizedBox(height: 12),
          TextField(
            controller: _phoneController,
            enabled: !_busy,
            keyboardType: TextInputType.phone,
            maxLength: 30,
            decoration: const InputDecoration(
              labelText: 'رقم هاتف العميل (اختياري)',
              counterText: '',
              prefixIcon: Icon(Icons.phone_rounded),
            ),
          ),
          const SizedBox(height: 12),
          Container(
            padding: const EdgeInsets.all(14),
            decoration: BoxDecoration(
              color: scheme.primaryContainer.withOpacity(0.4),
              borderRadius: BorderRadius.circular(16),
            ),
            child: Row(
              children: [
                Expanded(
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      Text(
                        'المدة',
                        style: TextStyle(
                          fontSize: 12,
                          color: scheme.onSurfaceVariant,
                        ),
                      ),
                      const SizedBox(height: 2),
                      Text(
                        _minutes > 0 ? formatMinutes(_minutes) : '—',
                        style: const TextStyle(
                          fontSize: 16,
                          fontWeight: FontWeight.w800,
                        ),
                      ),
                    ],
                  ),
                ),
                Column(
                  crossAxisAlignment: CrossAxisAlignment.end,
                  children: [
                    Text(
                      'التكلفة',
                      style: TextStyle(
                        fontSize: 12,
                        color: scheme.onSurfaceVariant,
                      ),
                    ),
                    const SizedBox(height: 2),
                    Text(
                      '${money(_cost)} ${widget.currency}',
                      style: TextStyle(
                        fontSize: 22,
                        fontWeight: FontWeight.w900,
                        color: scheme.primary,
                      ),
                    ),
                  ],
                ),
              ],
            ),
          ),
          Text(
            'السعر: ${money(widget.hourlyRate)} ${widget.currency} لكل ساعة',
            style: TextStyle(
              fontSize: 12,
              color: scheme.onSurfaceVariant,
            ),
          ),
          if (_error != null) _inlineError(_error!),
          const SizedBox(height: 14),
          FilledButton.icon(
            onPressed: _busy ? null : _submit,
            icon: _busy
                ? const SizedBox(
                    width: 18,
                    height: 18,
                    child: CircularProgressIndicator(strokeWidth: 2),
                  )
                : const Icon(Icons.play_arrow_rounded),
            label: Text(_busy ? 'جاري البدء...' : 'بدء الجلسة'),
          ),
        ],
      ),
    );
  }
}

class ExtendSessionSheet extends StatefulWidget {
  const ExtendSessionSheet({
    super.key,
    required this.api,
    required this.sessionId,
    required this.deviceName,
    required this.hourlyRate,
    required this.currency,
    required this.onUnauthorized,
  });

  final ApiClient api;
  final int sessionId;
  final String deviceName;
  final double hourlyRate;
  final String currency;
  final VoidCallback onUnauthorized;

  @override
  State<ExtendSessionSheet> createState() => _ExtendSessionSheetState();
}

class _ExtendSessionSheetState extends State<ExtendSessionSheet> {
  static const _presets = [15, 30, 60, 120];
  int? _selectedPreset = 15;
  final TextEditingController _customController = TextEditingController();
  bool _busy = false;
  String? _error;

  @override
  void dispose() {
    _customController.dispose();
    super.dispose();
  }

  int get _minutes {
    final custom = _customController.text.trim();
    if (custom.isNotEmpty) return int.tryParse(custom) ?? 0;
    return _selectedPreset ?? 0;
  }

  double get _addedCost => _minutes <= 0 ? 0 : (_minutes / 60.0) * widget.hourlyRate;

  Future<void> _submit() async {
    final minutes = _minutes;
    if (minutes < 1 || minutes > 240) {
      setState(() => _error = 'مدة التمديد لازم تكون من 1 لـ 240 دقيقة');
      return;
    }
    setState(() {
      _busy = true;
      _error = null;
    });
    try {
      await widget.api.extendSession(widget.sessionId, minutes);
      if (!mounted) return;
      Navigator.pop(context, true);
    } on ApiException catch (e) {
      if (!mounted) return;
      if (e.statusCode == 401) {
        Navigator.pop(context, false);
        widget.onUnauthorized();
        return;
      }
      setState(() {
        _busy = false;
        _error = e.message;
      });
    } catch (_) {
      if (!mounted) return;
      setState(() {
        _busy = false;
        _error = 'تعذر تمديد الوقت — جرّب تاني';
      });
    }
  }

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    return _sheetShell(
      context,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          const Text(
            'تمديد الوقت',
            style: TextStyle(fontSize: 20, fontWeight: FontWeight.w900),
          ),
          const SizedBox(height: 2),
          Text(
            widget.deviceName,
            style: TextStyle(color: scheme.onSurfaceVariant),
          ),
          const SizedBox(height: 16),
          Wrap(
            spacing: 8,
            runSpacing: 8,
            children: _presets.map((minutes) {
              final selected = _customController.text.trim().isEmpty &&
                  _selectedPreset == minutes;
              return ChoiceChip(
                label: Text('+ ${formatMinutes(minutes)}'),
                selected: selected,
                onSelected: _busy
                    ? null
                    : (_) => setState(() {
                          _selectedPreset = minutes;
                          _customController.clear();
                          _error = null;
                        }),
              );
            }).toList(),
          ),
          const SizedBox(height: 12),
          TextField(
            controller: _customController,
            enabled: !_busy,
            keyboardType: TextInputType.number,
            inputFormatters: [FilteringTextInputFormatter.digitsOnly],
            maxLength: 3,
            onChanged: (_) => setState(() {
              _selectedPreset = null;
              _error = null;
            }),
            decoration: const InputDecoration(
              labelText: 'أو مدة مخصصة',
              hintText: 'مثال: 20',
              suffixText: 'دقيقة',
              counterText: '',
              prefixIcon: Icon(Icons.more_time_rounded),
            ),
          ),
          const SizedBox(height: 12),
          Container(
            padding: const EdgeInsets.all(14),
            decoration: BoxDecoration(
              color: scheme.primaryContainer.withOpacity(0.4),
              borderRadius: BorderRadius.circular(16),
            ),
            child: Row(
              children: [
                Text(
                  _minutes > 0 ? '+ ${formatMinutes(_minutes)}' : '—',
                  style: const TextStyle(fontSize: 16, fontWeight: FontWeight.w800),
                ),
                const Spacer(),
                Text(
                  '+ ${money(_addedCost)} ${widget.currency}',
                  style: TextStyle(
                    fontSize: 22,
                    fontWeight: FontWeight.w900,
                    color: scheme.primary,
                  ),
                ),
              ],
            ),
          ),
          Text(
            'هيتم إضافة الوقت للمؤقت على البلايستيشن فورًا، والتكلفة بتضاف على الجلسة.',
            style: TextStyle(fontSize: 12, color: scheme.onSurfaceVariant),
          ),
          if (_error != null) _inlineError(_error!),
          const SizedBox(height: 14),
          FilledButton.icon(
            onPressed: _busy ? null : _submit,
            icon: _busy
                ? const SizedBox(
                    width: 18,
                    height: 18,
                    child: CircularProgressIndicator(strokeWidth: 2),
                  )
                : const Icon(Icons.more_time_rounded),
            label: Text(_busy ? 'جاري التمديد...' : 'تأكيد التمديد'),
          ),
        ],
      ),
    );
  }
}

class StopSessionDialog extends StatefulWidget {
  const StopSessionDialog({
    super.key,
    required this.api,
    required this.sessionId,
    required this.deviceName,
    required this.amount,
    required this.currency,
    required this.onUnauthorized,
  });

  final ApiClient api;
  final int sessionId;
  final String deviceName;
  final double amount;
  final String currency;
  final VoidCallback onUnauthorized;

  @override
  State<StopSessionDialog> createState() => _StopSessionDialogState();
}

class _StopSessionDialogState extends State<StopSessionDialog> {
  String _action = 'none';
  bool _busy = false;
  String? _error;

  Future<void> _submit() async {
    setState(() {
      _busy = true;
      _error = null;
    });
    try {
      await widget.api.stopSession(widget.sessionId, _action);
      if (!mounted) return;
      Navigator.pop(context, true);
    } on ApiException catch (e) {
      if (!mounted) return;
      if (e.statusCode == 401) {
        Navigator.pop(context, false);
        widget.onUnauthorized();
        return;
      }
      setState(() {
        _busy = false;
        _error = e.message;
      });
    } catch (_) {
      if (!mounted) return;
      setState(() {
        _busy = false;
        _error = 'تعذر إنهاء الجلسة — جرّب تاني';
      });
    }
  }

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    return AlertDialog(
      title: Text('إنهاء الجلسة على ${widget.deviceName}؟'),
      content: SingleChildScrollView(
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Text(
              'المبلغ المحصل: ${money(widget.amount)} ${widget.currency} (الجلسة مدفوعة مقدمًا).',
            ),
            const SizedBox(height: 12),
            DropdownButtonFormField<String>(
              value: _action,
              isExpanded: true,
              decoration: const InputDecoration(labelText: 'بعد إنهاء الجلسة'),
              items: const [
                DropdownMenuItem(
                  value: 'none',
                  child: Text('قفل اللعبة فقط'),
                ),
                DropdownMenuItem(
                  value: 'rest_mode',
                  child: Text('قفل اللعبة + وضع الراحة'),
                ),
                DropdownMenuItem(
                  value: 'turn_off',
                  child: Text('قفل اللعبة + إطفاء الجهاز'),
                ),
              ],
              onChanged: _busy
                  ? null
                  : (value) => setState(() => _action = value ?? 'none'),
            ),
            const SizedBox(height: 8),
            Text(
              _action == 'none'
                  ? 'المؤقت هيتلغى واللعبة هتقفل، والجهاز هيفضل شغال على القائمة الرئيسية.'
                  : _action == 'rest_mode'
                      ? 'البلايستيشن هيدخل وضع الراحة بعد قفل اللعبة.'
                      : 'البلايستيشن هيتقفل بالكامل بعد قفل اللعبة.',
              style: TextStyle(fontSize: 12.5, color: scheme.onSurfaceVariant),
            ),
            if (_error != null) _inlineError(_error!),
          ],
        ),
      ),
      actions: [
        TextButton(
          onPressed: _busy ? null : () => Navigator.pop(context, false),
          child: const Text('رجوع'),
        ),
        FilledButton(
          style: FilledButton.styleFrom(backgroundColor: scheme.error),
          onPressed: _busy ? null : _submit,
          child: Text(_busy ? 'جاري الإنهاء...' : 'تأكيد الإنهاء'),
        ),
      ],
    );
  }
}

// ---------------------------------------------------------------------------
// Customers page
// ---------------------------------------------------------------------------
class CustomersPage extends StatefulWidget {
  const CustomersPage({super.key, required this.api, required this.onUnauthorized});

  final ApiClient api;
  final VoidCallback onUnauthorized;

  @override
  State<CustomersPage> createState() => _CustomersPageState();
}

class _CustomersPageState extends State<CustomersPage> {
  final TextEditingController _searchController = TextEditingController();
  Timer? _debounce;
  List<Map<String, dynamic>> _customers = [];
  String _currency = 'ج.م';
  bool _loading = true;
  bool _inFlight = false;
  String? _error;

  @override
  void initState() {
    super.initState();
    _load();
  }

  @override
  void dispose() {
    _debounce?.cancel();
    _searchController.dispose();
    super.dispose();
  }

  Future<void> _load() async {
    if (_inFlight) return;
    _inFlight = true;
    try {
      final results = await Future.wait([
        widget.api.customers(q: _searchController.text),
        widget.api.getSettings(),
      ]);
      if (!mounted) return;
      setState(() {
        _customers = _asMapList(results[0]['customers']);
        _currency =
            _asMap(results[1]['settings'])['currency']?.toString() ?? 'ج.م';
        _error = null;
        _loading = false;
      });
    } on ApiException catch (e) {
      if (!mounted) return;
      if (e.statusCode == 401) {
        widget.onUnauthorized();
        return;
      }
      setState(() {
        _error = e.message;
        _loading = false;
      });
    } catch (_) {
      if (!mounted) return;
      setState(() {
        _error = 'تعذر تحميل العملاء';
        _loading = false;
      });
    } finally {
      _inFlight = false;
    }
  }

  void _onSearchChanged(String value) {
    _debounce?.cancel();
    _debounce = Timer(const Duration(milliseconds: 400), () {
      if (mounted) _load();
    });
  }

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    return Scaffold(
      appBar: AppBar(
        title: const Text('العملاء'),
        actions: [
          IconButton(
            tooltip: 'تحديث',
            onPressed: () => _load(),
            icon: const Icon(Icons.refresh_rounded),
          ),
        ],
      ),
      body: Column(
        children: [
          Padding(
            padding: const EdgeInsets.fromLTRB(16, 4, 16, 8),
            child: TextField(
              controller: _searchController,
              onChanged: _onSearchChanged,
              onSubmitted: (_) => _load(),
              decoration: InputDecoration(
                hintText: 'ابحث باسم العميل أو رقم الهاتف',
                prefixIcon: const Icon(Icons.search_rounded),
                suffixIcon: IconButton(
                  tooltip: 'مسح',
                  icon: const Icon(Icons.clear_rounded),
                  onPressed: () {
                    _searchController.clear();
                    _load();
                  },
                ),
              ),
            ),
          ),
          Expanded(
            child: _loading && _customers.isEmpty
                ? const Center(child: CircularProgressIndicator())
                : _customers.isEmpty
                    ? Center(
                        child: Padding(
                          padding: const EdgeInsets.all(24),
                          child: Column(
                            mainAxisSize: MainAxisSize.min,
                            children: [
                              Icon(Icons.people_outline_rounded,
                                  size: 56, color: scheme.onSurfaceVariant),
                              const SizedBox(height: 10),
                              Text(
                                _error ??
                                    'مفيش عملاء لسه — أول ما تبدأ جلسة باسم عميل هيظهر هنا',
                                textAlign: TextAlign.center,
                                style: TextStyle(color: scheme.onSurfaceVariant),
                              ),
                            ],
                          ),
                        ),
                      )
                    : RefreshIndicator(
                        onRefresh: _load,
                        child: ListView.separated(
                          padding: const EdgeInsets.fromLTRB(16, 4, 16, 24),
                          itemCount: _customers.length,
                          separatorBuilder: (_, __) => const SizedBox(height: 8),
                          itemBuilder: (context, index) {
                            final item = _customers[index];
                            final name = item['name']?.toString() ?? '';
                            final phone = item['phone']?.toString() ?? '';
                            final sessions = _toInt(item['sessions']);
                            final minutes = _toDouble(item['minutes']);
                            final spent = _toDouble(item['total_spent']);
                            final lastVisit = _toDouble(item['last_visit']);
                            final lastDevice = item['last_device']?.toString() ?? '';
                            return Card(
                              elevation: 0,
                              margin: EdgeInsets.zero,
                              shape: RoundedRectangleBorder(
                                borderRadius: BorderRadius.circular(16),
                                side: BorderSide(color: scheme.outlineVariant),
                              ),
                              child: Padding(
                                padding: const EdgeInsets.all(12),
                                child: Row(
                                  children: [
                                    CircleAvatar(
                                      backgroundColor:
                                          scheme.primary.withOpacity(0.12),
                                      child: Text(
                                        name.isNotEmpty ? name.substring(0, 1) : '؟',
                                        style: TextStyle(
                                          color: scheme.primary,
                                          fontWeight: FontWeight.w900,
                                        ),
                                      ),
                                    ),
                                    const SizedBox(width: 12),
                                    Expanded(
                                      child: Column(
                                        crossAxisAlignment: CrossAxisAlignment.start,
                                        children: [
                                          Text(
                                            name,
                                            style: const TextStyle(
                                              fontWeight: FontWeight.w800,
                                              fontSize: 15.5,
                                            ),
                                          ),
                                          if (phone.isNotEmpty)
                                            Text(
                                              phone,
                                              textDirection: TextDirection.ltr,
                                              style: TextStyle(
                                                fontSize: 12,
                                                color: scheme.onSurfaceVariant,
                                              ),
                                            ),
                                          const SizedBox(height: 4),
                                          Text(
                                            '$sessions جلسة • ${formatHours(minutes)}${lastDevice.isNotEmpty ? ' • $lastDevice' : ''}',
                                            style: TextStyle(
                                              fontSize: 12,
                                              color: scheme.onSurfaceVariant,
                                            ),
                                          ),
                                          Text(
                                            'آخر زيارة: ${formatDateTime(lastVisit)}',
                                            style: TextStyle(
                                              fontSize: 11.5,
                                              color: scheme.onSurfaceVariant,
                                            ),
                                          ),
                                        ],
                                      ),
                                    ),
                                    Column(
                                      crossAxisAlignment: CrossAxisAlignment.end,
                                      children: [
                                        Text(
                                          '${money(spent)} $_currency',
                                          style: TextStyle(
                                            fontWeight: FontWeight.w900,
                                            fontSize: 15,
                                            color: scheme.primary,
                                          ),
                                        ),
                                        Text(
                                          'إجمالي الإنفاق',
                                          style: TextStyle(
                                            fontSize: 10.5,
                                            color: scheme.onSurfaceVariant,
                                          ),
                                        ),
                                      ],
                                    ),
                                  ],
                                ),
                              ),
                            );
                          },
                        ),
                      ),
          ),
        ],
      ),
    );
  }
}

// ---------------------------------------------------------------------------
// History page
// ---------------------------------------------------------------------------
class HistoryPage extends StatefulWidget {
  const HistoryPage({super.key, required this.api, required this.onUnauthorized});

  final ApiClient api;
  final VoidCallback onUnauthorized;

  @override
  State<HistoryPage> createState() => _HistoryPageState();
}

class _HistoryPageState extends State<HistoryPage> {
  final TextEditingController _searchController = TextEditingController();
  Timer? _debounce;
  List<Map<String, dynamic>> _sessions = [];
  List<Map<String, dynamic>> _devices = [];
  int? _deviceFilter;
  DateTime? _dateFilter;
  String _currency = 'ج.م';
  bool _loading = true;
  bool _inFlight = false;
  bool _exporting = false;
  String? _error;

  @override
  void initState() {
    super.initState();
    _load();
  }

  @override
  void dispose() {
    _debounce?.cancel();
    _searchController.dispose();
    super.dispose();
  }

  String? get _dateParam => _dateFilter == null ? null : dateOnly(_dateFilter!);

  Future<void> _load() async {
    if (_inFlight) return;
    _inFlight = true;
    try {
      final results = await Future.wait([
        widget.api.sessions(
          limit: 200,
          q: _searchController.text,
          deviceId: _deviceFilter,
          date: _dateParam,
        ),
        widget.api.getSettings(),
        widget.api.overview(),
      ]);
      if (!mounted) return;
      setState(() {
        _sessions = _asMapList(results[0]['sessions']);
        _currency = _asMap(results[1]['settings'])['currency']?.toString() ?? 'ج.م';
        _devices = _asMapList(results[2]['devices']);
        _error = null;
        _loading = false;
      });
    } on ApiException catch (e) {
      if (!mounted) return;
      if (e.statusCode == 401) {
        widget.onUnauthorized();
        return;
      }
      setState(() {
        _error = e.message;
        _loading = false;
      });
    } catch (_) {
      if (!mounted) return;
      setState(() {
        _error = 'تعذر تحميل السجل';
        _loading = false;
      });
    } finally {
      _inFlight = false;
    }
  }

  void _onSearchChanged(String value) {
    _debounce?.cancel();
    _debounce = Timer(const Duration(milliseconds: 400), () {
      if (mounted) _load();
    });
  }

  Future<void> _pickDate() async {
    final now = DateTime.now();
    final picked = await showDatePicker(
      context: context,
      initialDate: _dateFilter ?? now,
      firstDate: DateTime(2020),
      lastDate: DateTime(now.year + 2),
    );
    if (picked == null) return;
    setState(() => _dateFilter = picked);
    await _load();
  }

  Map<String, String> _exportParams() {
    final params = <String, String>{};
    final q = _searchController.text.trim();
    if (q.isNotEmpty) params['q'] = q;
    if (_deviceFilter != null) params['device_id'] = '$_deviceFilter';
    if (_dateParam != null) params['date'] = _dateParam!;
    return params;
  }

  Future<void> _exportCsv() async {
    if (_exporting) return;
    setState(() => _exporting = true);
    try {
      final csv = await widget.api.fetchText(
        '/api/admin/sessions.csv',
        params: _exportParams(),
      );
      final stamp = DateTime.now().millisecondsSinceEpoch;
      final outcome = await saveAndShare(
        content: csv,
        filename: 'playtime-sessions-$stamp.csv',
        shareText: 'سجل جلسات Playtime Guard',
      );
      if (!mounted) return;
      if (outcome == 'shared') {
        _showSnack(context, 'تم تجهيز ملف CSV');
      } else if (outcome == 'copied') {
        _showSnack(context, 'اتنسخ محتوى CSV على الحافظة');
      } else {
        _showSnack(context, 'تعذر تصدير الملف', error: true);
      }
    } on ApiException catch (e) {
      if (!mounted) return;
      if (e.statusCode == 401) {
        widget.onUnauthorized();
        return;
      }
      _showSnack(context, e.message, error: true);
    } catch (_) {
      if (mounted) _showSnack(context, 'تعذر تصدير الملف', error: true);
    } finally {
      if (mounted) setState(() => _exporting = false);
    }
  }

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    final hasFilters = _deviceFilter != null ||
        _dateFilter != null ||
        _searchController.text.trim().isNotEmpty;
    return Scaffold(
      appBar: AppBar(
        title: const Text('سجل الجلسات'),
        actions: [
          IconButton(
            tooltip: 'تصدير CSV',
            onPressed: _exporting ? null : _exportCsv,
            icon: _exporting
                ? const SizedBox(
                    width: 18,
                    height: 18,
                    child: CircularProgressIndicator(strokeWidth: 2),
                  )
                : const Icon(Icons.file_download_rounded),
          ),
          IconButton(
            tooltip: 'تحديث',
            onPressed: () => _load(),
            icon: const Icon(Icons.refresh_rounded),
          ),
        ],
      ),
      body: Column(
        children: [
          Padding(
            padding: const EdgeInsets.fromLTRB(16, 4, 16, 6),
            child: TextField(
              controller: _searchController,
              onChanged: _onSearchChanged,
              onSubmitted: (_) => _load(),
              decoration: InputDecoration(
                hintText: 'ابحث بالعميل أو الهاتف أو الجهاز',
                prefixIcon: const Icon(Icons.search_rounded),
                suffixIcon: IconButton(
                  tooltip: 'مسح البحث',
                  icon: const Icon(Icons.clear_rounded),
                  onPressed: () {
                    _searchController.clear();
                    _load();
                  },
                ),
              ),
            ),
          ),
          Padding(
            padding: const EdgeInsets.fromLTRB(16, 0, 16, 8),
            child: Row(
              children: [
                Expanded(
                  child: DropdownButtonFormField<int?>(
                    value: _deviceFilter,
                    isExpanded: true,
                    decoration: const InputDecoration(
                      labelText: 'الجهاز',
                      prefixIcon: Icon(Icons.devices_other_rounded),
                      isDense: true,
                    ),
                    items: [
                      const DropdownMenuItem<int?>(
                        value: null,
                        child: Text('كل الأجهزة'),
                      ),
                      for (final d in _devices)
                        DropdownMenuItem<int?>(
                          value: _toInt(d['id']),
                          child: Text(d['name']?.toString() ?? 'PS4'),
                        ),
                    ],
                    onChanged: (value) {
                      setState(() => _deviceFilter = value);
                      _load();
                    },
                  ),
                ),
                const SizedBox(width: 8),
                Expanded(
                  child: InkWell(
                    borderRadius: BorderRadius.circular(12),
                    onTap: _pickDate,
                    child: InputDecorator(
                      decoration: InputDecoration(
                        labelText: 'التاريخ',
                        prefixIcon: const Icon(Icons.event_rounded),
                        isDense: true,
                        suffixIcon: _dateFilter == null
                            ? null
                            : IconButton(
                                tooltip: 'مسح التاريخ',
                                icon: const Icon(Icons.close_rounded, size: 18),
                                onPressed: () {
                                  setState(() => _dateFilter = null);
                                  _load();
                                },
                              ),
                      ),
                      child: Text(
                        _dateFilter == null ? 'كل التواريخ' : dateOnly(_dateFilter!),
                        textDirection: TextDirection.ltr,
                      ),
                    ),
                  ),
                ),
              ],
            ),
          ),
          Expanded(
            child: _loading && _sessions.isEmpty
                ? const Center(child: CircularProgressIndicator())
                : _sessions.isEmpty
                    ? Center(
                        child: Padding(
                          padding: const EdgeInsets.all(24),
                          child: Column(
                            mainAxisSize: MainAxisSize.min,
                            children: [
                              Icon(Icons.history_toggle_off_rounded,
                                  size: 56, color: scheme.onSurfaceVariant),
                              const SizedBox(height: 10),
                              Text(
                                _error ??
                                    (hasFilters
                                        ? 'مفيش نتايج مطابقة للبحث أو الفلتر'
                                        : 'مفيش جلسات منتهية لسه'),
                                textAlign: TextAlign.center,
                                style: TextStyle(color: scheme.onSurfaceVariant),
                              ),
                            ],
                          ),
                        ),
                      )
                    : RefreshIndicator(
                        onRefresh: _load,
                        child: ListView.separated(
                          padding: const EdgeInsets.fromLTRB(16, 4, 16, 24),
                          itemCount: _sessions.length,
                          separatorBuilder: (_, __) => const SizedBox(height: 8),
                          itemBuilder: (context, index) {
                            final item = _sessions[index];
                            final finished = item['status'] == 'finished';
                            final customer = item['customer_name']?.toString() ?? '';
                            final phone = item['customer_phone']?.toString() ?? '';
                            final deviceName = item['device_name']?.toString() ?? 'PS4';
                            final used = _toDouble(item['minutes_used']).round();
                            return Card(
                              elevation: 0,
                              margin: EdgeInsets.zero,
                              shape: RoundedRectangleBorder(
                                borderRadius: BorderRadius.circular(16),
                                side: BorderSide(color: scheme.outlineVariant),
                              ),
                              child: ListTile(
                                contentPadding: const EdgeInsets.symmetric(
                                    horizontal: 14, vertical: 6),
                                leading: CircleAvatar(
                                  backgroundColor: (finished
                                          ? Colors.green
                                          : Colors.red)
                                      .withOpacity(0.12),
                                  child: Icon(
                                    finished
                                        ? Icons.check_rounded
                                        : Icons.close_rounded,
                                    color: finished
                                        ? Colors.green.shade700
                                        : Colors.red.shade700,
                                  ),
                                ),
                                title: Text(
                                  '${deviceName}${customer.isNotEmpty ? ' — $customer' : ''}',
                                  style: const TextStyle(fontWeight: FontWeight.w800),
                                ),
                                subtitle: Text(
                                  '${formatDateTime(_toDouble(item['stopped_at']))}'
                                  '${phone.isNotEmpty ? ' • $phone' : ''}\n'
                                  'المدة: ${formatMinutes(used > 0 ? used : _toInt(item['duration_min']))}'
                                  '${finished ? '' : ' • ملغاة'}',
                                  style: TextStyle(
                                      color: scheme.onSurfaceVariant, height: 1.4),
                                ),
                                isThreeLine: true,
                                trailing: Text(
                                  '${money(_toDouble(item['amount']))} $_currency',
                                  style: TextStyle(
                                    fontWeight: FontWeight.w900,
                                    fontSize: 15,
                                    color: finished ? scheme.primary : Colors.grey,
                                  ),
                                ),
                              ),
                            );
                          },
                        ),
                      ),
          ),
        ],
      ),
    );
  }
}

// ---------------------------------------------------------------------------
// Reports page
// ---------------------------------------------------------------------------
class ReportsPage extends StatefulWidget {
  const ReportsPage({super.key, required this.api, required this.onUnauthorized});

  final ApiClient api;
  final VoidCallback onUnauthorized;

  @override
  State<ReportsPage> createState() => _ReportsPageState();
}

class _ReportsPageState extends State<ReportsPage> {
  int _days = 7;
  Map<String, dynamic>? _stats;
  String _currency = 'ج.م';
  bool _loading = true;
  bool _inFlight = false;
  String? _error;

  @override
  void initState() {
    super.initState();
    _load();
  }

  Future<void> _load({int? days}) async {
    if (_inFlight) return;
    if (days != null) _days = days;
    _inFlight = true;
    if (mounted) setState(() => _loading = true);
    try {
      final results = await Future.wait([
        widget.api.stats(days: _days),
        widget.api.getSettings(),
      ]);
      if (!mounted) return;
      setState(() {
        _stats = results[0];
        _currency = _asMap(results[1]['settings'])['currency']?.toString() ?? 'ج.م';
        _error = null;
        _loading = false;
      });
    } on ApiException catch (e) {
      if (!mounted) return;
      if (e.statusCode == 401) {
        widget.onUnauthorized();
        return;
      }
      setState(() {
        _error = e.message;
        _loading = false;
      });
    } catch (_) {
      if (!mounted) return;
      setState(() {
        _error = 'تعذر تحميل التقارير';
        _loading = false;
      });
    } finally {
      _inFlight = false;
    }
  }

  List<Widget> _sectionTitle(BuildContext context, String title) {
    return [
      Text(
        title,
        style: TextStyle(
          fontSize: 17,
          fontWeight: FontWeight.w800,
          color: Theme.of(context).colorScheme.onSurface,
        ),
      ),
      const SizedBox(height: 8),
    ];
  }

  List<Map<String, dynamic>> _buildPeaks() {
    final peaks = <Map<String, dynamic>>[];
    final peakRaw = _stats?['peak_hours'];
    if (peakRaw is List) {
      var maxPeak = 0;
      for (var h = 0; h < peakRaw.length && h < 24; h++) {
        final c = _toInt(peakRaw[h]);
        if (c > maxPeak) maxPeak = c;
      }
      for (var h = 0; h < peakRaw.length && h < 24; h++) {
        final c = _toInt(peakRaw[h]);
        if (c > 0) {
          peaks.add({
            'hour': h,
            'count': c,
            'ratio': maxPeak > 0 ? c / maxPeak : 0.0,
          });
        }
      }
      peaks.sort((a, b) => _toInt(b['count']).compareTo(_toInt(a['count'])));
      if (peaks.length > 6) peaks.removeRange(6, peaks.length);
    }
    return peaks;
  }

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    final daily = _asMapList(_stats?['daily']);
    final byDevice = _asMapList(_stats?['by_device']);
    final byCustomer = _asMapList(_stats?['by_customer']);
    final totals = _asMap(_stats?['totals']);
    final peaks = _buildPeaks();
    var maxDaily = 0.0;
    for (final day in daily) {
      final v = _toDouble(day['revenue']);
      if (v > maxDaily) maxDaily = v;
    }
    final totalSessions = _toInt(totals['sessions']);
    final avgSession =
        totalSessions > 0 ? _toDouble(totals['revenue']) / totalSessions : 0.0;
    return Scaffold(
      appBar: AppBar(
        title: const Text('التقارير والأرباح'),
        actions: [
          IconButton(
            tooltip: 'تحديث',
            onPressed: () => _load(),
            icon: const Icon(Icons.refresh_rounded),
          ),
        ],
      ),
      body: _loading && _stats == null
          ? const Center(child: CircularProgressIndicator())
          : RefreshIndicator(
              onRefresh: () => _load(),
              child: ListView(
                physics: const AlwaysScrollableScrollPhysics(),
                padding: const EdgeInsets.fromLTRB(16, 4, 16, 24),
                children: [
                  Row(
                    children: [
                      ChoiceChip(
                        label: const Text('7 أيام'),
                        selected: _days == 7,
                        onSelected: (_) => _load(days: 7),
                      ),
                      const SizedBox(width: 8),
                      ChoiceChip(
                        label: const Text('30 يوم'),
                        selected: _days == 30,
                        onSelected: (_) => _load(days: 30),
                      ),
                      const SizedBox(width: 8),
                      ChoiceChip(
                        label: const Text('90 يوم'),
                        selected: _days == 90,
                        onSelected: (_) => _load(days: 90),
                      ),
                      const Spacer(),
                      if (_loading)
                        const SizedBox(
                          width: 16,
                          height: 16,
                          child: CircularProgressIndicator(strokeWidth: 2),
                        ),
                    ],
                  ),
                  const SizedBox(height: 12),
                  if (_error != null)
                    Container(
                      margin: const EdgeInsets.only(bottom: 10),
                      padding: const EdgeInsets.all(12),
                      decoration: BoxDecoration(
                        color: scheme.errorContainer,
                        borderRadius: BorderRadius.circular(12),
                      ),
                      child: Text(
                        _error!,
                        style: TextStyle(color: scheme.onErrorContainer),
                      ),
                    ),
                  LayoutBuilder(
                    builder: (context, constraints) {
                      final width = (constraints.maxWidth - 10) / 2;
                      return Wrap(
                        spacing: 10,
                        runSpacing: 10,
                        children: [
                          SizedBox(
                            width: width,
                            child: _MetricCard(
                              icon: Icons.payments_rounded,
                              title: 'إجمالي الدخل',
                              value: '${money(_toDouble(totals['revenue']))} $_currency',
                              subtitle: 'خلال $_days يوم',
                            ),
                          ),
                          SizedBox(
                            width: width,
                            child: _MetricCard(
                              icon: Icons.receipt_long_rounded,
                              title: 'عدد الجلسات',
                              value: '$totalSessions',
                              subtitle: 'جلسات منتهية ومحصلة',
                              accent: Colors.green.shade700,
                            ),
                          ),
                          SizedBox(
                            width: width,
                            child: _MetricCard(
                              icon: Icons.timer_rounded,
                              title: 'ساعات اللعب',
                              value: formatHours(_toDouble(totals['minutes'])),
                              subtitle: 'إجمالي مدة الجلسات',
                            ),
                          ),
                          SizedBox(
                            width: width,
                            child: _MetricCard(
                              icon: Icons.trending_up_rounded,
                              title: 'متوسط الجلسة',
                              value: '${money(avgSession)} $_currency',
                              subtitle: 'متوسط دخل الجلسة',
                              accent: scheme.tertiary,
                            ),
                          ),
                        ],
                      );
                    },
                  ),
                  const SizedBox(height: 18),
                  ..._sectionTitle(context, 'الدخل اليومي'),
                  if (daily.isEmpty)
                    Text('مفيش بيانات لسه',
                        style: TextStyle(color: scheme.onSurfaceVariant))
                  else
                    Card(
                      elevation: 0,
                      margin: EdgeInsets.zero,
                      shape: RoundedRectangleBorder(
                        borderRadius: BorderRadius.circular(18),
                        side: BorderSide(color: scheme.outlineVariant),
                      ),
                      child: Padding(
                        padding: const EdgeInsets.all(14),
                        child: Column(
                          children: daily.reversed.map((day) {
                            final revenue = _toDouble(day['revenue']);
                            final count = _toInt(day['sessions']);
                            final minutes = _toDouble(day['minutes']);
                            final date = day['date']?.toString() ?? '';
                            final shortDate =
                                date.length >= 10 ? date.substring(5) : date;
                            return Padding(
                              padding: const EdgeInsets.symmetric(vertical: 6),
                              child: Row(
                                children: [
                                  SizedBox(
                                    width: 50,
                                    child: Text(
                                      shortDate,
                                      textDirection: TextDirection.ltr,
                                      style: const TextStyle(
                                        fontWeight: FontWeight.w700,
                                        fontSize: 12.5,
                                      ),
                                    ),
                                  ),
                                  Expanded(
                                    child: ClipRRect(
                                      borderRadius: BorderRadius.circular(6),
                                      child: LinearProgressIndicator(
                                        minHeight: 10,
                                        value: maxDaily > 0 ? revenue / maxDaily : 0,
                                        backgroundColor:
                                            scheme.surfaceContainerHighest,
                                      ),
                                    ),
                                  ),
                                  const SizedBox(width: 8),
                                  SizedBox(
                                    width: 108,
                                    child: Column(
                                      crossAxisAlignment: CrossAxisAlignment.end,
                                      children: [
                                        Text(
                                          '${money(revenue)} $_currency',
                                          style: const TextStyle(
                                            fontWeight: FontWeight.w800,
                                            fontSize: 12.5,
                                          ),
                                        ),
                                        Text(
                                          '$count جلسة • ${formatHours(minutes)}',
                                          style: TextStyle(
                                            fontSize: 10.5,
                                            color: scheme.onSurfaceVariant,
                                          ),
                                        ),
                                      ],
                                    ),
                                  ),
                                ],
                              ),
                            );
                          }).toList(),
                        ),
                      ),
                    ),
                  const SizedBox(height: 18),
                  ..._sectionTitle(context, 'أكثر أوقات الذروة'),
                  if (peaks.isEmpty)
                    Text('مفيش بيانات لسه',
                        style: TextStyle(color: scheme.onSurfaceVariant))
                  else
                    Card(
                      elevation: 0,
                      margin: EdgeInsets.zero,
                      shape: RoundedRectangleBorder(
                        borderRadius: BorderRadius.circular(18),
                        side: BorderSide(color: scheme.outlineVariant),
                      ),
                      child: Padding(
                        padding: const EdgeInsets.all(14),
                        child: Column(
                          children: peaks.map((p) {
                            final hour = _toInt(p['hour']);
                            return Padding(
                              padding: const EdgeInsets.symmetric(vertical: 6),
                              child: Row(
                                children: [
                                  SizedBox(
                                    width: 50,
                                    child: Text(
                                      '${hour.toString().padLeft(2, '0')}:00',
                                      textDirection: TextDirection.ltr,
                                      style: const TextStyle(
                                        fontWeight: FontWeight.w700,
                                        fontSize: 12.5,
                                      ),
                                    ),
                                  ),
                                  Expanded(
                                    child: ClipRRect(
                                      borderRadius: BorderRadius.circular(6),
                                      child: LinearProgressIndicator(
                                        minHeight: 10,
                                        value: _toDouble(p['ratio']).clamp(0.0, 1.0),
                                        backgroundColor:
                                            scheme.surfaceContainerHighest,
                                        color: scheme.tertiary,
                                      ),
                                    ),
                                  ),
                                  const SizedBox(width: 8),
                                  SizedBox(
                                    width: 60,
                                    child: Text(
                                      '${_toInt(p['count'])} جلسة',
                                      textAlign: TextAlign.end,
                                      style: TextStyle(
                                        fontSize: 11.5,
                                        color: scheme.onSurfaceVariant,
                                      ),
                                    ),
                                  ),
                                ],
                              ),
                            );
                          }).toList(),
                        ),
                      ),
                    ),
                  const SizedBox(height: 18),
                  ..._sectionTitle(context, 'أفضل العملاء'),
                  if (byCustomer.isEmpty)
                    Text('مفيش عملاء مسجلين في الفترة دي',
                        style: TextStyle(color: scheme.onSurfaceVariant))
                  else
                    ...byCustomer.map(
                      (item) => Card(
                        elevation: 0,
                        margin: const EdgeInsets.only(bottom: 8),
                        shape: RoundedRectangleBorder(
                          borderRadius: BorderRadius.circular(16),
                          side: BorderSide(color: scheme.outlineVariant),
                        ),
                        child: ListTile(
                          leading: CircleAvatar(
                            backgroundColor: scheme.tertiary.withOpacity(0.12),
                            child: Icon(Icons.person_rounded, color: scheme.tertiary),
                          ),
                          title: Text(
                            item['name']?.toString() ?? '',
                            style: const TextStyle(fontWeight: FontWeight.w800),
                          ),
                          subtitle: Text(
                            '${_toInt(item['sessions'])} جلسة • ${formatHours(_toDouble(item['minutes']))}',
                          ),
                          trailing: Text(
                            '${money(_toDouble(item['revenue']))} $_currency',
                            style: TextStyle(
                              fontWeight: FontWeight.w900,
                              color: scheme.primary,
                            ),
                          ),
                        ),
                      ),
                    ),
                  const SizedBox(height: 18),
                  ..._sectionTitle(context, 'الدخل حسب الجهاز'),
                  if (byDevice.isEmpty)
                    Text('مفيش جلسات في الفترة دي',
                        style: TextStyle(color: scheme.onSurfaceVariant))
                  else
                    ...byDevice.map(
                      (item) => Card(
                        elevation: 0,
                        margin: const EdgeInsets.only(bottom: 8),
                        shape: RoundedRectangleBorder(
                          borderRadius: BorderRadius.circular(16),
                          side: BorderSide(color: scheme.outlineVariant),
                        ),
                        child: ListTile(
                          leading: CircleAvatar(
                            backgroundColor: scheme.primary.withOpacity(0.12),
                            child: Icon(Icons.sports_esports_rounded,
                                color: scheme.primary),
                          ),
                          title: Text(
                            item['device_name']?.toString() ?? 'PS4',
                            style: const TextStyle(fontWeight: FontWeight.w800),
                          ),
                          subtitle: Text(
                              '${_toInt(item['sessions'])} جلسة في $_days يوم'),
                          trailing: Text(
                            '${money(_toDouble(item['revenue']))} $_currency',
                            style: TextStyle(
                              fontWeight: FontWeight.w900,
                              color: scheme.primary,
                            ),
                          ),
                        ),
                      ),
                    ),
                ],
              ),
            ),
    );
  }
}

// ---------------------------------------------------------------------------
// Settings page
// ---------------------------------------------------------------------------
class SettingsPage extends StatefulWidget {
  const SettingsPage({
    super.key,
    required this.api,
    required this.onUnauthorized,
    required this.onShopNameChanged,
    required this.onLogoutRequested,
  });

  final ApiClient api;
  final VoidCallback onUnauthorized;
  final Future<void> Function(String name) onShopNameChanged;
  final VoidCallback onLogoutRequested;

  @override
  State<SettingsPage> createState() => _SettingsPageState();
}

class _SettingsPageState extends State<SettingsPage> {
  final TextEditingController _rateController = TextEditingController();
  final TextEditingController _shopController = TextEditingController();
  final TextEditingController _currencyController = TextEditingController();
  final TextEditingController _currentPinController = TextEditingController();
  final TextEditingController _newPinController = TextEditingController();
  final TextEditingController _confirmPinController = TextEditingController();
  String _powerAction = 'rest_mode';
  bool _closeGame = true;
  bool _startWithSystem = true;
  bool _loading = true;
  bool _saving = false;
  bool _changingPin = false;
  bool _exportingBackup = false;
  String? _error;
  String? _pinError;
  final LocalAuthentication _biometricAuth = LocalAuthentication();

  @override
  void initState() {
    super.initState();
    _load();
  }

  @override
  void dispose() {
    _rateController.dispose();
    _shopController.dispose();
    _currencyController.dispose();
    _currentPinController.dispose();
    _newPinController.dispose();
    _confirmPinController.dispose();
    super.dispose();
  }

  Future<void> _load() async {
    try {
      final result = await widget.api.getSettings();
      if (!mounted) return;
      final s = _asMap(result['settings']);
      setState(() {
        _rateController.text = _toDouble(s['hourly_rate'], 10).toString();
        _shopController.text = s['shop_name']?.toString() ?? 'Playtime Guard';
        _currencyController.text = s['currency']?.toString() ?? 'ج.م';
        final power = s['power_action']?.toString() ?? 'rest_mode';
        _powerAction = ['turn_off', 'rest_mode', 'none'].contains(power)
            ? power
            : 'rest_mode';
        _closeGame = s['close_game'] == true;
        _startWithSystem = s['start_with_system'] == true;
        _error = null;
        _loading = false;
      });
    } on ApiException catch (e) {
      if (!mounted) return;
      if (e.statusCode == 401) {
        widget.onUnauthorized();
        return;
      }
      setState(() {
        _error = e.message;
        _loading = false;
      });
    } catch (_) {
      if (!mounted) return;
      setState(() {
        _error = 'تعذر تحميل الإعدادات';
        _loading = false;
      });
    }
  }

  Future<void> _save() async {
    final rate = double.tryParse(_rateController.text.trim());
    final shop = _shopController.text.trim();
    final currency = _currencyController.text.trim();
    if (rate == null || rate <= 0) {
      _showSnack(context, 'سعر الساعة لازم يكون رقم أكبر من صفر', error: true);
      return;
    }
    if (shop.isEmpty) {
      _showSnack(context, 'اكتب اسم المحل', error: true);
      return;
    }
    if (currency.isEmpty) {
      _showSnack(context, 'اكتب العملة (مثل ج.م)', error: true);
      return;
    }
    setState(() => _saving = true);
    try {
      await widget.api.updateSettings({
        'hourly_rate': rate,
        'shop_name': shop,
        'currency': currency,
        'power_action': _powerAction,
        'close_game': _closeGame,
        'start_with_system': _startWithSystem,
      });
      await widget.onShopNameChanged(shop);
      if (!mounted) return;
      _showSnack(context, 'تم حفظ الإعدادات');
    } on ApiException catch (e) {
      if (!mounted) return;
      if (e.statusCode == 401) {
        widget.onUnauthorized();
        return;
      }
      _showSnack(context, e.message, error: true);
    } catch (_) {
      if (mounted) _showSnack(context, 'تعذر حفظ الإعدادات', error: true);
    } finally {
      if (mounted) setState(() => _saving = false);
    }
  }

  Future<void> _changePin() async {
    final current = _currentPinController.text.trim();
    final next = _newPinController.text.trim();
    final confirm = _confirmPinController.text.trim();
    if (current.isEmpty) {
      setState(() => _pinError = 'اكتب الرقم السري الحالي');
      return;
    }
    if (next.length < 4 || next.length > 20) {
      setState(() => _pinError = 'الرقم السري الجديد لازم يكون من 4 لـ 20 خانة');
      return;
    }
    if (next != confirm) {
      setState(() => _pinError = 'تأكيد الرقم السري مش مطابق');
      return;
    }
    setState(() {
      _changingPin = true;
      _pinError = null;
    });
    try {
      await widget.api.changePin(current, next);
      if (!mounted) return;
      _currentPinController.clear();
      _newPinController.clear();
      _confirmPinController.clear();
      _showSnack(context, 'تم تغيير الرقم السري بنجاح');
    } on ApiException catch (e) {
      if (!mounted) return;
      if (e.statusCode == 401) {
        widget.onUnauthorized();
        return;
      }
      setState(() => _pinError = e.message);
    } catch (_) {
      if (mounted) setState(() => _pinError = 'تعذر تغيير الرقم السري');
    } finally {
      if (mounted) setState(() => _changingPin = false);
    }
  }

  Widget _sectionTitle(BuildContext context, String title) {
    return Padding(
      padding: const EdgeInsets.only(bottom: 8, top: 4),
      child: Text(
        title,
        style: TextStyle(
          fontSize: 16,
          fontWeight: FontWeight.w800,
          color: Theme.of(context).colorScheme.onSurface,
        ),
      ),
    );
  }

  Widget _card(BuildContext context, {required Widget child}) {
    final scheme = Theme.of(context).colorScheme;
    return Card(
      elevation: 0,
      margin: const EdgeInsets.only(bottom: 16),
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(18),
        side: BorderSide(color: scheme.outlineVariant),
      ),
      child: Padding(padding: const EdgeInsets.all(14), child: child),
    );
  }

  Future<void> _toggleBiometric(bool value) async {
    if (value) {
      var supported = false;
      var enrolled = false;
      try {
        supported = await _biometricAuth.isDeviceSupported();
        if (supported) {
          final available = await _biometricAuth.getAvailableBiometrics();
          enrolled = available.isNotEmpty;
        }
      } catch (_) {
        supported = false;
      }
      if (!mounted) return;
      if (!supported || !enrolled) {
        _showSnack(
          context,
          'قفل البصمة مش متاح — سجّل بصمة أو قفل شاشة من إعدادات الموبايل الأول',
          error: true,
        );
        return;
      }
    }
    await AppSettings.setBiometricLock(value);
    if (!mounted) return;
    _showSnack(
      context,
      value ? 'تم تفعيل قفل التطبيق بالبصمة' : 'تم إلغاء قفل التطبيق',
    );
  }

  Future<void> _downloadBackup() async {
    if (_exportingBackup) return;
    setState(() => _exportingBackup = true);
    try {
      final json = await widget.api.fetchText('/api/admin/backup');
      final stamp = DateTime.now().millisecondsSinceEpoch;
      final outcome = await saveAndShare(
        content: json,
        filename: 'playtime-guard-backup-$stamp.json',
        shareText: 'نسخة احتياطية Playtime Guard',
      );
      if (!mounted) return;
      if (outcome == 'shared') {
        _showSnack(context, 'تم تجهيز النسخة الاحتياطية');
      } else if (outcome == 'copied') {
        _showSnack(context, 'اتنسخ محتوى النسخة الاحتياطية على الحافظة');
      } else {
        _showSnack(context, 'تعذر تجهيز النسخة الاحتياطية', error: true);
      }
    } on ApiException catch (e) {
      if (!mounted) return;
      if (e.statusCode == 401) {
        widget.onUnauthorized();
        return;
      }
      _showSnack(context, e.message, error: true);
    } catch (_) {
      if (mounted) _showSnack(context, 'تعذر تجهيز النسخة الاحتياطية', error: true);
    } finally {
      if (mounted) setState(() => _exportingBackup = false);
    }
  }

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    return Scaffold(
      appBar: AppBar(
        title: const Text('الإعدادات'),
        actions: [
          IconButton(
            tooltip: 'تحديث',
            onPressed: () => _load(),
            icon: const Icon(Icons.refresh_rounded),
          ),
        ],
      ),
      body: _loading
          ? const Center(child: CircularProgressIndicator())
          : ListView(
              padding: const EdgeInsets.fromLTRB(16, 4, 16, 24),
              children: [
                if (_error != null) _inlineError(_error!),
                _sectionTitle(context, 'بيانات المحل والتسعير'),
                _card(
                  context,
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.stretch,
                    children: [
                      TextField(
                        controller: _shopController,
                        maxLength: 60,
                        decoration: const InputDecoration(
                          labelText: 'اسم المحل',
                          counterText: '',
                          prefixIcon: Icon(Icons.storefront_rounded),
                        ),
                      ),
                      const SizedBox(height: 12),
                      Row(
                        children: [
                          Expanded(
                            child: TextField(
                              controller: _rateController,
                              keyboardType: const TextInputType.numberWithOptions(
                                  decimal: true),
                              decoration: const InputDecoration(
                                labelText: 'سعر الساعة',
                                prefixIcon: Icon(Icons.payments_rounded),
                              ),
                            ),
                          ),
                          const SizedBox(width: 10),
                          SizedBox(
                            width: 110,
                            child: TextField(
                              controller: _currencyController,
                              maxLength: 10,
                              decoration: const InputDecoration(
                                labelText: 'العملة',
                                counterText: '',
                              ),
                            ),
                          ),
                        ],
                      ),
                      const SizedBox(height: 8),
                      Text(
                        'السعر الجديد بيتطبق على الجلسات الجديدة فقط.',
                        style: TextStyle(
                          fontSize: 12,
                          color: scheme.onSurfaceVariant,
                        ),
                      ),
                    ],
                  ),
                ),
                _sectionTitle(context, 'سلوك البلايستيشن'),
                _card(
                  context,
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.stretch,
                    children: [
                      DropdownButtonFormField<String>(
                        value: _powerAction,
                        isExpanded: true,
                        decoration: const InputDecoration(
                          labelText: 'عند انتهاء الوقت',
                          prefixIcon: Icon(Icons.timer_off_rounded),
                        ),
                        items: const [
                          DropdownMenuItem(
                            value: 'rest_mode',
                            child: Text('قفل اللعبة + وضع الراحة'),
                          ),
                          DropdownMenuItem(
                            value: 'turn_off',
                            child: Text('قفل اللعبة + إطفاء الجهاز'),
                          ),
                          DropdownMenuItem(
                            value: 'none',
                            child: Text('قفل اللعبة فقط'),
                          ),
                        ],
                        onChanged: (value) => setState(
                            () => _powerAction = value ?? 'rest_mode'),
                      ),
                      const SizedBox(height: 6),
                      SwitchListTile(
                        contentPadding: EdgeInsets.zero,
                        title: const Text('قفل اللعبة عند انتهاء الوقت'),
                        subtitle: const Text('يقفل اللعبة المفتوحة تلقائيًا'),
                        value: _closeGame,
                        onChanged: (v) => setState(() => _closeGame = v),
                      ),
                      SwitchListTile(
                        contentPadding: EdgeInsets.zero,
                        title: const Text('تشغيل الخدمة مع النظام'),
                        subtitle: const Text(
                          'تسجيل الخدمة في GoldHEN AutoRun تلقائيًا مع كل تشغيل للجهاز',
                        ),
                        value: _startWithSystem,
                        onChanged: (v) => setState(() => _startWithSystem = v),
                      ),
                    ],
                  ),
                ),
                FilledButton.icon(
                  onPressed: _saving ? null : _save,
                  icon: _saving
                      ? const SizedBox(
                          width: 18,
                          height: 18,
                          child: CircularProgressIndicator(strokeWidth: 2),
                        )
                      : const Icon(Icons.save_rounded),
                  label: Text(_saving ? 'جاري الحفظ...' : 'حفظ الإعدادات'),
                ),
                const SizedBox(height: 24),
                _sectionTitle(context, 'تغيير الرقم السري'),
                _card(
                  context,
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.stretch,
                    children: [
                      TextField(
                        controller: _currentPinController,
                        obscureText: true,
                        keyboardType: TextInputType.number,
                        decoration: const InputDecoration(
                          labelText: 'الرقم السري الحالي',
                          prefixIcon: Icon(Icons.lock_rounded),
                        ),
                      ),
                      const SizedBox(height: 10),
                      TextField(
                        controller: _newPinController,
                        obscureText: true,
                        keyboardType: TextInputType.number,
                        decoration: const InputDecoration(
                          labelText: 'الرقم السري الجديد',
                          prefixIcon: Icon(Icons.lock_open_rounded),
                        ),
                      ),
                      const SizedBox(height: 10),
                      TextField(
                        controller: _confirmPinController,
                        obscureText: true,
                        keyboardType: TextInputType.number,
                        decoration: const InputDecoration(
                          labelText: 'تأكيد الرقم السري الجديد',
                          prefixIcon: Icon(Icons.verified_user_rounded),
                        ),
                      ),
                      if (_pinError != null) _inlineError(_pinError!),
                      const SizedBox(height: 12),
                      OutlinedButton.icon(
                        onPressed: _changingPin ? null : _changePin,
                        icon: _changingPin
                            ? const SizedBox(
                                width: 18,
                                height: 18,
                                child: CircularProgressIndicator(strokeWidth: 2),
                              )
                            : const Icon(Icons.password_rounded),
                        label: Text(_changingPin
                            ? 'جاري التغيير...'
                            : 'تغيير الرقم السري'),
                      ),
                    ],
                  ),
                ),
                _sectionTitle(context, 'إعدادات التطبيق على الموبايل'),
                _card(
                  context,
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.stretch,
                    children: [
                      ValueListenableBuilder<bool>(
                        valueListenable: AppSettings.darkMode,
                        builder: (context, value, _) => SwitchListTile(
                          contentPadding: EdgeInsets.zero,
                          secondary: const Icon(Icons.dark_mode_rounded),
                          title: const Text('الوضع الليلي'),
                          subtitle: const Text('خلفية غامقة مريحة للعين'),
                          value: value,
                          onChanged: (v) => AppSettings.setDarkMode(v),
                        ),
                      ),
                      const Divider(height: 1),
                      ValueListenableBuilder<bool>(
                        valueListenable: AppSettings.notifications,
                        builder: (context, value, _) => SwitchListTile(
                          contentPadding: EdgeInsets.zero,
                          secondary: const Icon(Icons.notifications_active_rounded),
                          title: const Text('التنبيهات الفورية'),
                          subtitle: const Text(
                            'تنبيهات انتهاء الجلسة وقرب انتهائها وفصل الأجهزة',
                          ),
                          value: value,
                          onChanged: (v) => AppSettings.setNotifications(v),
                        ),
                      ),
                      const Divider(height: 1),
                      ValueListenableBuilder<bool>(
                        valueListenable: AppSettings.biometricLock,
                        builder: (context, value, _) => SwitchListTile(
                          contentPadding: EdgeInsets.zero,
                          secondary: const Icon(Icons.fingerprint_rounded),
                          title: const Text('قفل التطبيق بالبصمة'),
                          subtitle: const Text(
                            'يطلب بصمة أو قفل الشاشة عند فتح التطبيق',
                          ),
                          value: value,
                          onChanged: (v) => _toggleBiometric(v),
                        ),
                      ),
                    ],
                  ),
                ),
                _sectionTitle(context, 'نسخة احتياطية'),
                _card(
                  context,
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.stretch,
                    children: [
                      Text(
                        'تنزيل ملف JSON فيه الإعدادات والأجهزة وكل الجلسات — احتفظ بيه كنسخة احتياطية.',
                        style: TextStyle(
                          fontSize: 12.5,
                          color: scheme.onSurfaceVariant,
                          height: 1.5,
                        ),
                      ),
                      const SizedBox(height: 12),
                      FilledButton.tonalIcon(
                        onPressed: _exportingBackup ? null : _downloadBackup,
                        icon: _exportingBackup
                            ? const SizedBox(
                                width: 18,
                                height: 18,
                                child: CircularProgressIndicator(strokeWidth: 2),
                              )
                            : const Icon(Icons.backup_rounded),
                        label: Text(
                          _exportingBackup
                              ? 'جاري تجهيز النسخة...'
                              : 'تنزيل نسخة احتياطية (JSON)',
                        ),
                      ),
                    ],
                  ),
                ),
                _sectionTitle(context, 'الحساب'),
                _card(
                  context,
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.stretch,
                    children: [
                      Text(
                        'Playtime Guard — التحكم عن بعد في أجهزة PlayStation 4 المهكرة (GoldHEN).\n'
                        'كل الأوامر بتمر عبر سيرفرك الخاص، والبلايستيشن هو اللي بيتصل بالسيرفر.',
                        style: TextStyle(
                          fontSize: 12.5,
                          color: scheme.onSurfaceVariant,
                          height: 1.5,
                        ),
                      ),
                      const SizedBox(height: 12),
                      OutlinedButton.icon(
                        style: OutlinedButton.styleFrom(
                          foregroundColor: scheme.error,
                          side: BorderSide(color: scheme.error.withOpacity(0.5)),
                        ),
                        onPressed: widget.onLogoutRequested,
                        icon: const Icon(Icons.logout_rounded),
                        label: const Text('تسجيل الخروج'),
                      ),
                    ],
                  ),
                ),
              ],
            ),
    );
  }
}
