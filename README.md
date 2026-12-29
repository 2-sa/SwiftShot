# SwiftShot

أداة تصوير شاشة وتعديل سريع **خفيفة وسريعة جداً** لنظامي Windows 10/11 و macOS 14.0+ (Apple Silicon)، مبنية بلغة **Native C++20** (و Objective-C++20 على macOS) بدون `.NET` أو أي مكتبات خارجية، وبخصوصية تامة (**100% Offline**).

[![Latest Release](https://img.shields.io/github/v/release/2-sa/SwiftShot?style=flat-square&color=5865F2)](https://github.com/2-sa/SwiftShot/releases/latest)
[![Platform](https://img.shields.io/badge/platform-Windows%2010%20%7C%2011%20x64-1E1F22?style=flat-square)](https://github.com/2-sa/SwiftShot/releases/latest)
[![macOS](https://img.shields.io/badge/macOS-14.0%2B%20arm64-1E1F22?style=flat-square)](https://github.com/2-sa/SwiftShot/releases/latest)

## التحميل

حمّل أحدث إصدار مباشرة من صفحة الإصدارات:

- **Windows (x64):** **[⬇️ تحميل SwiftShot-Setup.exe](https://github.com/2-sa/SwiftShot/releases/latest)** (~**650 KB** فقط — لا يحتاج تثبيت `.NET` أو أي متطلبات إضافية).
- **macOS (Apple Silicon `arm64`, macOS 14.0+):** **[⬇️ تحميل SwiftShot-macOS-arm64.dmg](https://github.com/2-sa/SwiftShot/releases/latest)**

## المميزات

- **خفيف جداً:** يستهلك ~**3–6 MB** فقط من الذاكرة في الخلفية.
- **خصوصية كاملة:** بدون أي تتبع أو رفع صور؛ كل الصور تُحفظ **خالية من بيانات EXIF**.
- **7 أدوات تعديل فورية:**
  - قلم حر (Pen) بمؤشر ويندوز الأصلي
  - خط مستقيم (Line)
  - سهم (Arrow)
  - مستطيل (Rectangle)
  - مظلّل شفاف (Highlighter) بمسار موحّد
  - نص عربي وإنجليزي (RTL/LTR)
  - تغبيش / بكسلة (Pixelate)
- **دعم الشاشات المتعددة و High-DPI (`PerMonitorV2`)** مع زر ملء الشاشة (`⛶`).
- **واجهة داكنة أنيقة** متناسقة مع شريط المهام في جميع الجهات (يمين، يسار، فوق، تحت).
- **تلميح ديناميكي للاختصار** عند تمرير الماوس على أيقونة الشريط.
- **إعدادات بسيطة ومرتبة:** مجلد الحفظ، التشغيل مع ويندوز، الاختصار، الصيغة (`PNG`/`JPG`)، إظهار/إيقاف الإشعارات، والتحديث التلقائي.
- **تحديث بضغطة زر** من GitHub Releases مع التحقق الإلزامي من بصمة **SHA-256**.

## اختصارات لوحة المفاتيح

| الاختصار | الوظيفة |
| :--- | :--- |
| `PrintScreen` (أو اختيارك) | بدء التقاط الشاشة |
| `Ctrl + C` | نسخ التحديد إلى الحافظة |
| `Ctrl + S` | حفظ الصورة |
| `Ctrl + Z` | تراجع |
| `Ctrl + Y` | إعادة |
| `Ctrl + A` / زر `⛶` | التبديل بين الشاشة النشطة ← كل الشاشات ← إلغاء التحديد |
| `Esc` | إغلاق |

## macOS (Apple Silicon `arm64`, macOS 14.0+)

- **التثبيت:** افتح `SwiftShot-macOS-arm64.dmg` واسحب `SwiftShot.app` إلى مجلد `Applications`.
- **الاختصار الافتراضي:** `⌘ + Shift + X` لبدء التقاط الشاشة (قابل للتخصيص من نافذة الإعدادات).
- **صلاحية تسجيل الشاشة (لمرة واحدة):** فعّل SwiftShot من `إعدادات النظام ← الخصوصية والأمان ← تسجيل الشاشة`.
- **التشغيل الأول (نسخة غير موقّعة):** لأن الحزمة غير موقّعة بشهادة مطوّر Apple، افتح `إعدادات النظام ← الخصوصية والأمان` واضغط **`Open Anyway`** (الفتح على أي حال) عند التشغيل الأول.
- **التحديثات:** يعرض التطبيق إشعاراً فقط عند توفّر تحديث جديد عند بدء التشغيل، ويمكن تثبيته يدوياً بضغطة واحدة من الإعدادات بعد التحقق الإلزامي من بصمة `SHA-256`. بعد التحديث، إذا لم يعمل الالتقاط مباشرةً، احذف SwiftShot من قائمة **تسجيل الشاشة** بالزر `(-)` ثم أعد إضافته.

## الخصوصية والأمان

- الكود الشبكي معزول تماماً داخل `src/app/UpdateService.cpp` (Windows) و `src/macos/UpdateServiceMac.mm` (macOS) للتحقق من تحديثات GitHub فقط.
- لا يُسمح إلا بروابط `HTTPS` على المنفذ `443` من نطاقات GitHub الرسمية مع متابعة يدوية لإعادة التوجيه.
- أي ملف تحديث يُرفض تلقائياً إذا لم تتطابق بصمة `SHA-256` الخاصة به مع `SHA256SUMS.txt`.
- يُتحقق من ذلك آلياً في كل بناء عبر اختبارات `PrivacyAuditTests`.

## البناء والاختبار

### Windows (x64)

```powershell
cmake -B build -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

المتطلبات: Visual Studio 2022 (MSVC C++20) و CMake 3.20+.

### macOS (Apple Silicon `arm64`, macOS 14.0+)

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

المتطلبات: macOS 14.0+ (Apple Silicon)، Xcode Command Line Tools و CMake 3.20+.
