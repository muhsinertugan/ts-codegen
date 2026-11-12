// Keeps the ts_codegen_modules target non-empty when an app has no C++
// TurboModules (only Kotlin/Swift ones): React Native links every autolinked
// C++ target, so it must exist and be a real (object) library.
