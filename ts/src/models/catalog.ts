// Stress-test model #4: Catalog.
// Exercises combinations none of the three gold-standard models cover on
// their own: three levels of struct nesting, an array of enum values, an
// optional field at a non-top-level struct, an optional array, a numeric
// enum, and every form of Record<K, V> — string-keyed (native nlohmann object
// support), enum-keyed, numeric-enum-keyed, and optional (the last three need
// cpp/include/json/record_support.hpp; see `needsRecordSupport` in
// cpp/src/generator/emitter.cpp).

export enum StockZone {
  Front = "front",
  Back = "back",
  Overflow = "overflow",
}

// Numeric enum: on the wire these are 0, 1, 2 — not "Floor", "Middle", "Top".
export enum ShelfLevel {
  Floor,
  Middle,
  Top,
}

export interface Dimensions {
  widthCm: number;
  heightCm: number;
  depthCm: number;
}

export interface Product {
  sku: string;
  name: string;
  dimensions: Dimensions; // struct nested two levels below Catalog
  zones: StockZone[]; // array of enum values
  shelf: ShelfLevel; // numeric enum
  discountPct?: number; // optional primitive on a non-top-level struct
}

export interface Catalog {
  catalogId: string;
  products: Product[]; // array of nested structs
  stockBySku: Record<string, number>; // Record<string, V>
  zoneCapacity: Record<StockZone, number>; // Record<EnumType, V>
  capacityByShelf?: Record<ShelfLevel, number>; // optional, numeric-enum-keyed Record
  featuredSkus?: string[]; // optional array
}
