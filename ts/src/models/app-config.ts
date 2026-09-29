// Gold-Standard model #3: App Config.
// Exercises: nested struct, booleans, optional values, numeric tuning, locales.

export interface FeatureFlags {
  darkMode: boolean;
  betaSearch: boolean;
}

export interface AppConfig {
  appName: string;
  buildNumber: number;
  defaultLocale: string;
  flags: FeatureFlags;
  supportedLocales: string[];
  cacheTtlSeconds?: number; // optional tuning value
  telemetryEnabled: boolean;
}
