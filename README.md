# Horizons Connect

**One mouse and keyboard for your Mac and Windows PC, plus a fast remote desktop, over a plain network cable.**
No account, no server, no IP addresses to type. [اقرأ بالعربي](#بالعربي)

## Download

| | File |
|---|---|
| **Mac** (macOS 13 or later, Apple silicon and Intel) | [HorizonsConnect-mac.zip](../../releases/latest/download/HorizonsConnect-mac.zip) |
| **Windows** (Windows 10 or 11, 64-bit) | [HorizonsConnect.exe](../../releases/latest/download/HorizonsConnect.exe) |

Start with the Mac app: it creates the pairing key that Windows needs.

## What it does

- **Shared mouse and keyboard.** Push the pointer past the edge of one screen and it appears on the other computer.
- **Shared clipboard.** Copy text, formatted text, pictures, files or folders on one computer and paste them on the other.
- **Windows shortcuts on the Mac.** While the PC controls the Mac, Ctrl+C, Alt+Tab, Alt+Shift, Alt+F4, Home/End, Win+arrows and more work as they do on Windows.
- **Remote desktop both ways.** See and control the other computer's main screen, with sound.
- **Works before sign-in and without a monitor.** Control a Mac from its sign-in window, even with no screen attached.
- **Internet over the cable.** One button lets the Mac use the PC's internet connection.
- **Automatic.** Starts with both computers and reconnects by itself. Uses the cable first and Wi-Fi as a fallback.
- **Private.** Traffic is encrypted (ChaCha20-Poly1305) with a key that only your two computers have.

## Set up

1. Connect the two computers with a network cable. A Cat5e or Cat6 cable gives 1000 Mbit/s.
2. **Mac:** unzip, move *Horizons Connect* to Applications and open it. The app is not notarized by Apple, so the first time macOS blocks it: go to **System Settings → Privacy & Security → Open Anyway**. Then allow **Accessibility**, **Screen Recording** and **Local Network**.
3. **Mac:** click **Save files for the Windows PC…** and choose a USB drive.
4. **Windows:** copy the `HorizonsConnect-Windows` folder from the drive and open `HorizonsConnect.exe`. The app is not signed, so SmartScreen may appear: **More info → Run anyway**.
5. Delete the folder from the USB drive.

> **Keep `horizons.key` private.** Anyone who has that file and is on your network can control both computers. Never share or upload it.

To update Windows later, open the newer `HorizonsConnect.exe`. It keeps the installed key.

## Shortcuts

| Keys (Mac / Windows) | |
|---|---|
| ⌃⌥R / Ctrl+Alt+R | Open or close the other computer's screen |
| ⌃⌥X / Ctrl+Alt+X | Return control here at once, and close the remote screen |
| ⌃⌥L / Ctrl+Alt+L | Turn crossing at the screen edge on or off |

⌘ and Ctrl are swapped between the two systems, so ⌘C on the Mac keyboard copies on Windows. You can turn that off.

### Windows shortcuts while the PC controls the Mac

| On the PC keyboard | On the Mac |
|---|---|
| Ctrl+C, V, X, Z, A, S, F… / Ctrl+Y | The same action / redo |
| Alt+Tab | Switch apps |
| Alt+Shift, Win+Space | Next input language |
| Win, Win+S, Win+R | Spotlight |
| Alt+F4 | Close the window, or quit the app if it is the last one |
| Win+arrows | Left half, right half, fill the screen, restore or minimize |
| Win+D, E, I, Tab | Desktop, Finder, System Settings, Mission Control |
| Home, End, Ctrl+arrows, Ctrl+Backspace | Line and word movement as on Windows |
| PrintScreen, Win+PrintScreen, Win+Shift+S | Screenshot to the clipboard, to a file, of an area |
| Ctrl+Shift+Esc | Activity Monitor |
| Finder: Enter, F2, Delete, Ctrl+X then Ctrl+V | Open, rename, move to Trash, move files |
| Browser: F5, Alt+Left, Ctrl+H, F12 | Reload, back, history, developer tools |
| Terminal: Ctrl+C | Stops the running command |

Win plus any other key sends the Mac's own Control key. Win+L always locks the PC. Keep *Swap Ctrl and Command* ticked on Windows. To get plain Mac keys, untick *Windows shortcuts when the PC controls this Mac*.

## Good to know

- Windows admin prompts, the Windows lock screen and Ctrl+Alt+Del must be handled on the PC itself.
- While a Mac password field is active, macOS can hide the keyboard from the app.
- Remote desktop shows the main display only.
- Copies up to 100 MB are sent at once. Bigger ones are sent when you move to the other computer or have its screen open; paste when the progress in the window reaches the end. Cut files are copied, never removed from the first computer. Passwords marked as private by a password manager are not sent. Both computers need version 1.6.
- Received files are kept in a cache folder until a few newer ones arrive (`~/Library/Caches/DeskLink/Clipboard` on the Mac, `%LOCALAPPDATA%\HorizonsConnect\Clipboard` on Windows).
- *Internet over the cable* uses Windows Internet Connection Sharing. The PC needs its own internet, for example Wi-Fi.
- *Work before sign-in* (Mac) lets the PC control the Mac at its sign-in window. It installs a copy in `/Library/Application Support/HorizonsConnect` and a file in `/Library/LaunchAgents`; untick it to remove both. After updating the Mac app, click the box again to update that copy. It cannot run before a FileVault disk is unlocked.
- A Mac with no monitor gets a virtual 1920×1080 screen until one is connected. This uses an undocumented macOS feature, so a future macOS version could break it.

## How it works

`core/` is shared C++: discovery, encryption, input ownership and video packets. Each computer announces itself on every network port using IPv6 link-local multicast, so no address setup is needed. Input travels as an ordered stream that is resent until confirmed. Video is hardware H.264: ScreenCaptureKit and VideoToolbox on the Mac, Desktop Duplication and Media Foundation on Windows.

## Build

On a Mac with Xcode:

```bash
brew install mingw-w64
./build.sh
```

The Windows program is cross-compiled. `test/test.cpp` and `test/clip.cpp` run two computers against each other on one Mac, and `test/winkeys.cpp` checks every Windows shortcut.

## License

[MIT](LICENSE). The Windows program also contains the GCC and MinGW-w64 runtime libraries, which have their own licenses.

## More from the same developer

### AskVibes
Anonymous questions and ask-me-anything.

- [App Store](https://apps.apple.com/app/id6836278016)
- [Google Play](https://play.google.com/store/apps/details?id=com.hakemy.askhakemyvibes)
- [askvibes.com](https://askvibes.com)

---

<div dir="rtl">

## بالعربي

**ماوس وكيبورد واحد للماك والويندوز، مع Remote Desktop سريع، عبر كابل نت عادي.** من غير حساب ولا سيرفر ولا كتابة IP.

### المميزات
- **ماوس وكيبورد مشترك:** حرّك الماوس لحافة الشاشة ينتقل للجهاز التاني.
- **نسخ ولصق بين الجهازين:** انسخ نص أو صورة أو ملفات أو فولدرات على جهاز والصقها على التاني. محتاج نسخة 1.6 على الجهازين.
- **اختصارات الويندوز على الماك:** Ctrl+C وAlt+Tab وAlt+Shift لتبديل اللغة وAlt+F4 وWin+الأسهم وغيرهم بيشتغلوا على الماك زي الويندوز.
- **شاشة الجهاز التاني:** اعرضها واتحكم فيها من الناحيتين، بالصوت.
- **نت عبر الكابل:** زرار واحد يخلي الماك ياخد النت من الويندوز.
- **من غير شاشة وقبل تسجيل الدخول:** تقدر تتحكم في الماك من الويندوز على شاشة الدخول، حتى لو مفيش شاشة متوصلة بيه.
- **تلقائي:** بيشتغل مع بداية الجهازين ويتوصل لوحده.
- **مشفّر:** بمفتاح موجود على جهازيك بس.

### التسطيب
1. وصّل الجهازين بكابل نت. كابل Cat5e أو Cat6 أحسن.
2. **الماك:** فك الضغط وانقل البرنامج لفولدر Applications وافتحه. أول مرة macOS هيمنعه لأنه مش موثّق من Apple: افتح **System Settings ثم Privacy & Security ثم Open Anyway**. بعدها وافق على Accessibility وScreen Recording وLocal Network.
3. **الماك:** اضغط **Save files for the Windows PC** واختار فلاشة.
4. **الويندوز:** انقل فولدر `HorizonsConnect-Windows` من الفلاشة وافتح `HorizonsConnect.exe`. لو ظهر SmartScreen اختار **More info** ثم **Run anyway**.
5. امسح الفولدر من الفلاشة.

**ماتشاركش ملف `horizons.key` مع حد:** اللي معاه الملف ده وعلى نفس الشبكة يقدر يتحكم في الجهازين.

### الاختصارات
- **Ctrl+Alt+R:** فتح وقفل شاشة الجهاز التاني.
- **Ctrl+Alt+X:** رجوع التحكم فورًا وقفل الشاشة.
- **Ctrl+Alt+L:** تشغيل ووقف التنقل من الحافة.

### الترخيص
المشروع برخصة [MIT](LICENSE): مسموح لأي حد يستخدمه ويعدّله وينشره، بشرط يسيب نص الرخصة.

### تطبيقاتنا التانية
**AskVibes**، أسئلة مجهولة واسألني أي حاجة: [App Store](https://apps.apple.com/app/id6836278016) · [Google Play](https://play.google.com/store/apps/details?id=com.hakemy.askhakemyvibes) · [askvibes.com](https://askvibes.com)

</div>
