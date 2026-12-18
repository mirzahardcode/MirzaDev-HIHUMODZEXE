# ProGuard / R8 Rules for HIHU MODZ

-keep class com.mirzadev.hihumodz.** { *; }
-keepclassmembers class com.mirzadev.hihumodz.** { *; }

# HIHU MODZ: kode app sengaja tidak di-keep di sini.
# Component manifest & native method di-keep otomatis oleh AGP / default rules.
