// Stress-test model #4: Catalog.
// Exercises combinations none of the three gold-standard models cover on
// their own: three levels of struct nesting, an array of enum values, an
// optional field at a non-top-level struct, an optional array, and both
// forms of Record<K, V> — string-keyed (native nlohmann object support) and
// enum-keyed (needs cpp/include/json/record_support.hpp; see
// cpp/src/generator/emitter.cpp's `nonStringKeyedMap` branch).

export enum StockZone {
  Front = "front",
  Back = "back",
  Overflow = "overflow",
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
  discountPct?: number; // optional primitive on a non-top-level struct
}

export interface Catalog {
  catalogId: string;
  products: Product[]; // array of nested structs
  stockBySku: Record<string, number>; // Record<string, V>
  zoneCapacity: Record<StockZone, number>; // Record<EnumType, V>
  featuredSkus?: string[]; // optional array
}
