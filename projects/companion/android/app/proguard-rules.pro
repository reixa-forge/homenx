# CardsNX release rules. Libraries in use (OkHttp, kotlinx.serialization,
# Coil, CameraX) ship their own consumer rules.

# Keep @Serializable classes' generated serializers.
-keepclassmembers @kotlinx.serialization.Serializable class dev.reixaforge.cardsnx.** {
    *** Companion;
    kotlinx.serialization.KSerializer serializer(...);
}
-keep,includedescriptorclasses class dev.reixaforge.cardsnx.**$$serializer { *; }

# OkHttp optional platform classes.
-dontwarn org.bouncycastle.**
-dontwarn org.conscrypt.**
-dontwarn org.openjsse.**
