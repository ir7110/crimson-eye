# Eye - Crimson

عين ASCII ثلاثية الأبعاد باللون الأحمر، تلاحق الماوس أو اللمس، أو عيونك عن طريق الكاميرا (MediaPipe Face Mesh).

افتح `index.html` عبر GitHub Pages، واضغط "شغّل الكاميرا".

## خلفية ويندوز (بدون برامج إضافية)

`wallpaper-app/CrimsonEye.exe`: برنامج صغير يحط العين خلف أيقونات سطح المكتب ويلاحق الماوس.
- يظهر له أيقونة جنب الساعة، كليك يمين عليها للإغلاق، وتشغيله مع ويندوز، وإخفاء النصوص، و60/30 FPS.
- يوقف الرسم تقريبًا لما تكون فيه نافذة مكبّرة أو لعبة بملء الشاشة.

البناء من لينكس:
```
x86_64-w64-mingw32-windres icon.rc -O coff -o icon.res.o
x86_64-w64-mingw32-gcc -O2 -municode -mwindows crimson_eye.c icon.res.o -o CrimsonEye.exe -lgdi32 -luser32 -lshell32 -ladvapi32 -lm -static
```
