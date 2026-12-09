# ProGuard / R8 Rules for HIHU MODZ

-keep class com.mirzadev.hihumodz.** { *; }
-keepclassmembers class com.mirzadev.hihumodz.** { *; }

# Keep Compose & AndroidX components
-keep class androidx.compose.** { *; }
-dontwarn androidx.compose.**
