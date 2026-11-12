// ===========================================================================
// Gold-Standard schemas — the *extracted* contract for each reference model.
// This is exactly what the Phase 3 parser must produce and what the C++ side
// mirrors. Keeping it explicit lets us diff TS<->C++ for parity in tests.
// ===========================================================================
import type { ModelSchema } from "./supported-subset";

const f = (
  name: string,
  tsType: string,
  category: ModelSchema["fields"][number]["category"],
  optional = false,
  isArray = false,
) => ({ name, tsType, category, optional, isArray });

export const USER_PROFILE_SCHEMA: ModelSchema = {
  name: "UserProfile",
  cppKind: "struct",
  fields: [
    f("id", "string", "primitive"),
    f("displayName", "string", "primitive"),
    f("age", "number", "primitive"),
    f("verified", "boolean", "primitive"),
    f("tier", "AccountTier", "enum"),
    f("roles", "string", "array", false, true),
    f("addresses", "Address", "array", false, true),
    f("email", "string", "primitive", true),
    f("createdAtEpoch", "number", "primitive"),
  ],
};

export const API_RESPONSE_SCHEMA: ModelSchema = {
  name: "ApiResponse",
  cppKind: "struct",
  fields: [
    f("status", "ResponseStatus", "enum"),
    f("requestId", "string", "primitive"),
    f("items", "ApiItem", "array", false, true),
    f("total", "number", "primitive"),
    f("elapsedMs", "number", "primitive"),
    f("error", "ApiError", "model", true),
  ],
};

export const APP_CONFIG_SCHEMA: ModelSchema = {
  name: "AppConfig",
  cppKind: "struct",
  fields: [
    f("appName", "string", "primitive"),
    f("buildNumber", "number", "primitive"),
    f("defaultLocale", "string", "primitive"),
    f("flags", "FeatureFlags", "model"),
    f("supportedLocales", "string", "array", false, true),
    f("cacheTtlSeconds", "number", "primitive", true),
    f("telemetryEnabled", "boolean", "primitive"),
  ],
};

export const GOLD_STANDARD: ModelSchema[] = [
  USER_PROFILE_SCHEMA,
  API_RESPONSE_SCHEMA,
  APP_CONFIG_SCHEMA,
];

// --- Nested struct schemas referenced by the gold models -------------------
export const ADDRESS_SCHEMA: ModelSchema = {
  name: "Address",
  cppKind: "struct",
  fields: [
    f("kind", "AddressKind", "enum"),
    f("street", "string", "primitive"),
    f("city", "string", "primitive"),
    f("postalCode", "string", "primitive"),
    f("country", "string", "primitive"),
  ],
};

export const API_ITEM_SCHEMA: ModelSchema = {
  name: "ApiItem",
  cppKind: "struct",
  fields: [
    f("id", "string", "primitive"),
    f("score", "number", "primitive"),
    f("pinned", "boolean", "primitive"),
  ],
};

export const API_ERROR_SCHEMA: ModelSchema = {
  name: "ApiError",
  cppKind: "struct",
  fields: [
    f("code", "number", "primitive"),
    f("message", "string", "primitive"),
  ],
};

export const FEATURE_FLAGS_SCHEMA: ModelSchema = {
  name: "FeatureFlags",
  cppKind: "struct",
  fields: [
    f("darkMode", "boolean", "primitive"),
    f("betaSearch", "boolean", "primitive"),
  ],
};

// --- Enum schemas (cppKind "enum class"; field names are the members) ------
const e = (name: string) => f(name, name, "enum");

export const ACCOUNT_TIER_SCHEMA: ModelSchema = {
  name: "AccountTier",
  cppKind: "enum class",
  fields: [e("Free"), e("Pro"), e("Enterprise")],
};

export const ADDRESS_KIND_SCHEMA: ModelSchema = {
  name: "AddressKind",
  cppKind: "enum class",
  fields: [e("Home"), e("Work"), e("Billing")],
};

export const RESPONSE_STATUS_SCHEMA: ModelSchema = {
  name: "ResponseStatus",
  cppKind: "enum class",
  fields: [e("Ok"), e("Error")],
};

export const NESTED_SCHEMAS: ModelSchema[] = [
  ADDRESS_SCHEMA,
  API_ITEM_SCHEMA,
  API_ERROR_SCHEMA,
  FEATURE_FLAGS_SCHEMA,
];

export const ENUM_SCHEMAS: ModelSchema[] = [
  ACCOUNT_TIER_SCHEMA,
  ADDRESS_KIND_SCHEMA,
  RESPONSE_STATUS_SCHEMA,
];

// --- Stress-test model (catalog.ts): the harder combinations ---------------
const rec = (name: string, keyType: string, tsType: string, optional = false) => ({
  name,
  tsType,
  category: "map" as const,
  optional,
  isArray: false,
  keyType,
});

export const STOCK_ZONE_SCHEMA: ModelSchema = {
  name: "StockZone",
  cppKind: "enum class",
  fields: [e("Front"), e("Back"), e("Overflow")],
};

export const SHELF_LEVEL_SCHEMA: ModelSchema = {
  name: "ShelfLevel",
  cppKind: "enum class",
  fields: [e("Floor"), e("Middle"), e("Top")],
};

export const DIMENSIONS_SCHEMA: ModelSchema = {
  name: "Dimensions",
  cppKind: "struct",
  fields: [
    f("widthCm", "number", "primitive"),
    f("heightCm", "number", "primitive"),
    f("depthCm", "number", "primitive"),
  ],
};

export const PRODUCT_SCHEMA: ModelSchema = {
  name: "Product",
  cppKind: "struct",
  fields: [
    f("sku", "string", "primitive"),
    f("name", "string", "primitive"),
    f("dimensions", "Dimensions", "model"),
    f("zones", "StockZone", "array", false, true),
    f("shelf", "ShelfLevel", "enum"),
    f("discountPct", "number", "primitive", true),
  ],
};

export const CATALOG_SCHEMA: ModelSchema = {
  name: "Catalog",
  cppKind: "struct",
  fields: [
    f("catalogId", "string", "primitive"),
    f("products", "Product", "array", false, true),
    rec("stockBySku", "string", "number"),
    rec("zoneCapacity", "StockZone", "number"),
    rec("capacityByShelf", "ShelfLevel", "number", true),
    f("featuredSkus", "string", "array", true, true),
  ],
};

export const STRESS_SCHEMAS: ModelSchema[] = [
  STOCK_ZONE_SCHEMA,
  SHELF_LEVEL_SCHEMA,
  DIMENSIONS_SCHEMA,
  PRODUCT_SCHEMA,
  CATALOG_SCHEMA,
];

/** Complete contract: enums + nested structs + top-level models + stress test. */
export const ALL_SCHEMAS: ModelSchema[] = [
  ...ENUM_SCHEMAS,
  ...NESTED_SCHEMAS,
  ...GOLD_STANDARD,
  ...STRESS_SCHEMAS,
];
