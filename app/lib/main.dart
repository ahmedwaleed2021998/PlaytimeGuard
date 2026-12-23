import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_localizations/flutter_localizations.dart';
import 'package:http/http.dart' as http;
import 'package:shared_preferences/shared_preferences.dart';

void main() {
  WidgetsFlutterBinding.ensureInitialized();
  runApp(const PlaytimeGuardApp());
}

class PlaytimeGuardApp extends StatelessWidget {
  const PlaytimeGuardApp({super.key});

  @override
  Widget build(BuildContext context) {
    final scheme = ColorScheme.fromSeed(
      seedColor: const Color(0xFF5B4BDB),
      brightness: Brightness.light,
    );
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
      theme: ThemeData(
        useMaterial3: true,
        colorScheme: scheme,
        scaffoldBackgroundColor: const Color(0xFFF6F4FC),
        appBarTheme: AppBarTheme(
          backgroundColor: const Color(0xFFF6F4FC),
          surfaceTintColor: Colors.transparent,
          elevation: 0,
          centerTitle: false,
          titleTextStyle: TextStyle(
            color: scheme.onSurface,
            fontSize: 20,
            fontWeight: FontWeight.w800,
          ),
        ),
        inputDecorationTheme: const InputDecorationTheme(
          border: OutlineInputBorder(),
          filled: true,
          fillColor: Colors.white,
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
      ),
      home: const AppRoot(),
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
  }) =>
      _request('POST', '/api/admin/sessions/start', {
        'device_id': deviceId,
        'duration_min': minutes,
        'customer_name': customerName,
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

  Future<Map<String, dynamic>> sessions({int limit = 100}) =>
      _request('GET', '/api/admin/sessions?limit=$limit');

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

// ---------------------------------------------------------------------------
// Root: login / shell
// ---------------------------------------------------------------------------
class AppRoot extends StatefulWidget {
  const AppRoot({super.key});

  @override
  State<AppRoot> createState() => _AppRootState();
}

class _AppRootState extends State<AppRoot> {
  bool _loading = true;
  String _serverUrl = '';
  String _token = '';
  String _shopName = 'Playtime Guard';
  String? _notice;

  @override
  void initState() {
    super.initState();
    _loadPrefs();
  }

  Future<void> _loadPrefs() async {
    final prefs = await SharedPreferences.getInstance();
    if (!mounted) return;
    setState(() {
      _serverUrl = prefs.getString('server_url') ?? '';
      _token = prefs.getString('admin_token') ?? '';
      _shopName = prefs.getString('shop_name') ?? 'Playtime Guard';
      _loading = false;
    });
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
    });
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
        destinations: const [
          NavigationDestination(
            icon: Icon(Icons.devices_other_rounded),
            selectedIcon: Icon(Icons.sports_esports_rounded),
            label: 'الأجهزة',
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
      for (final device in devices) {
        final session = device['session'];
        if (session is Map) {
          remaining[_toInt(device['id'])] = _toInt(session['remaining_seconds']);
        }
      }
      setState(() {
        _data = data;
        _devices = devices;
        _remaining = remaining;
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
      ),
    );
    if (ok == true) await _reloadAfterAction('تم بدء الجلسة');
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
    final month = _toDouble(totals['month']);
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
                      subtitle: '${_toInt(totals['today_sessions'])} جلسة',
                    ),
                  ),
                  SizedBox(
                    width: width,
                    child: _MetricCard(
                      icon: Icons.calendar_month_rounded,
                      title: 'دخل الشهر',
                      value: '${money(month)} $currency',
                      subtitle: '${_toInt(totals['month_sessions'])} جلسة',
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
        color: Colors.white,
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
  });

  final Map<String, dynamic> device;
  final int remainingSeconds;
  final String currency;
  final VoidCallback onStart;
  final VoidCallback onExtend;
  final VoidCallback onStop;
  final ValueChanged<String> onMenuAction;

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
  });

  final ApiClient api;
  final int deviceId;
  final String deviceName;
  final double hourlyRate;
  final String currency;
  final VoidCallback onUnauthorized;

  @override
  State<StartSessionSheet> createState() => _StartSessionSheetState();
}

class _StartSessionSheetState extends State<StartSessionSheet> {
  static const _presets = [30, 60, 90, 120];
  int? _selectedPreset = 30;
  final TextEditingController _customController = TextEditingController();
  final TextEditingController _customerController = TextEditingController();
  bool _busy = false;
  String? _error;

  @override
  void dispose() {
    _customController.dispose();
    _customerController.dispose();
    super.dispose();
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
  List<Map<String, dynamic>> _sessions = [];
  String _currency = 'ج.م';
  bool _loading = true;
  bool _inFlight = false;
  String? _error;

  @override
  void initState() {
    super.initState();
    _load();
  }

  Future<void> _load() async {
    if (_inFlight) return;
    _inFlight = true;
    try {
      final results = await Future.wait([
        widget.api.sessions(limit: 100),
        widget.api.getSettings(),
      ]);
      if (!mounted) return;
      setState(() {
        _sessions = _asMapList(results[0]['sessions']);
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
        _error = 'تعذر تحميل السجل';
        _loading = false;
      });
    } finally {
      _inFlight = false;
    }
  }

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    return Scaffold(
      appBar: AppBar(
        title: const Text('سجل الجلسات'),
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
                          _error ?? 'مفيش جلسات منتهية لسه',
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
                          contentPadding:
                              const EdgeInsets.symmetric(horizontal: 14, vertical: 6),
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
                            '${formatDateTime(_toDouble(item['stopped_at']))}\n'
                            'المدة: ${formatMinutes(used > 0 ? used : _toInt(item['duration_min']))}'
                            '${finished ? '' : ' • ملغاة'}',
                            style: TextStyle(color: scheme.onSurfaceVariant, height: 1.4),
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

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    final daily = _asMapList(_stats?['daily']);
    final byDevice = _asMapList(_stats?['by_device']);
    final totals = _asMap(_stats?['totals']);
    var maxDaily = 0.0;
    for (final day in daily) {
      final v = _toDouble(day['revenue']);
      if (v > maxDaily) maxDaily = v;
    }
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
                        label: const Text('آخر 7 أيام'),
                        selected: _days == 7,
                        onSelected: (_) => _load(days: 7),
                      ),
                      const SizedBox(width: 8),
                      ChoiceChip(
                        label: const Text('آخر 30 يوم'),
                        selected: _days == 30,
                        onSelected: (_) => _load(days: 30),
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
                      padding: const EdgeInsets.all(12),
                      decoration: BoxDecoration(
                        color: Colors.red.shade50,
                        borderRadius: BorderRadius.circular(12),
                      ),
                      child: Text(
                        _error!,
                        style: TextStyle(color: Colors.red.shade800),
                      ),
                    ),
                  Row(
                    children: [
                      Expanded(
                        child: _MetricCard(
                          icon: Icons.payments_rounded,
                          title: 'إجمالي الدخل',
                          value: '${money(_toDouble(totals['revenue']))} $_currency',
                          subtitle: 'خلال $_days يوم',
                        ),
                      ),
                      const SizedBox(width: 10),
                      Expanded(
                        child: _MetricCard(
                          icon: Icons.receipt_long_rounded,
                          title: 'عدد الجلسات',
                          value: '${_toInt(totals['sessions'])}',
                          subtitle: 'جلسات منتهية ومحصلة',
                          accent: Colors.green.shade700,
                        ),
                      ),
                    ],
                  ),
                  const SizedBox(height: 18),
                  Text(
                    'الدخل اليومي',
                    style: TextStyle(
                      fontSize: 17,
                      fontWeight: FontWeight.w800,
                      color: scheme.onSurface,
                    ),
                  ),
                  const SizedBox(height: 8),
                  if (daily.isEmpty)
                    Text(
                      'مفيش بيانات لسه',
                      style: TextStyle(color: scheme.onSurfaceVariant),
                    )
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
                            final date = day['date']?.toString() ?? '';
                            final shortDate =
                                date.length >= 10 ? date.substring(5) : date;
                            return Padding(
                              padding: const EdgeInsets.symmetric(vertical: 6),
                              child: Row(
                                children: [
                                  SizedBox(
                                    width: 54,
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
                                  const SizedBox(width: 10),
                                  SizedBox(
                                    width: 92,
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
                                          '$count جلسة',
                                          style: TextStyle(
                                            fontSize: 11,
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
                  Text(
                    'الدخل حسب الجهاز',
                    style: TextStyle(
                      fontSize: 17,
                      fontWeight: FontWeight.w800,
                      color: scheme.onSurface,
                    ),
                  ),
                  const SizedBox(height: 8),
                  if (byDevice.isEmpty)
                    Text(
                      'مفيش جلسات في الفترة دي',
                      style: TextStyle(color: scheme.onSurfaceVariant),
                    )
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
  String? _error;
  String? _pinError;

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
