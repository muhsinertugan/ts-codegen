// ===========================================================================
// Supported Subset of TypeScript (The Contract)
// ===========================================================================
// Single source of truth for *what the generator accepts* and *how each
// construct maps to C++17*. Anything not listed here is rejected on purpose,
// so generated C++ stays beginner-friendly and provably mappable.
//
//   TS construct                     ->  C++17 target            container
//   ----------------------------------------------------------------------
//   interface                        ->  struct
//   type alias (object literal)      ->  struct
//   string enum / numeric enum       ->  enum class
//   string                           ->  std::string
//   number                           ->  double
//   boolean                          ->  bool
//   field?: T   (optional)           ->  std::optional<T>
//   T[] / Array<T>                   ->  std::vector<T>
//   Record<K, V>                     ->  std::unordered_map<K, V> / std::map
//   <interface ref>                  ->  nested struct (by value)
//   <enum ref>                       ->  enum class value
//
// Explicitly NOT supported in the MVP: unions, intersections, generics
// (except Record<K, V>), tuples, index signatures, functions/methods, Date,
// Map/Set, any, unknown.
// ===========================================================================

/** Primitive TS types the parser is allowed to see. */
export const SUPPORTED_PRIMITIVES = ["string", "number", "boolean"] as const;
export type SupportedPrimitive = (typeof SUPPORTED_PRIMITIVES)[number];

/** TS surface a single field may be reduced to after extraction. */
export type FieldCategory = "primitive" | "enum" | "model" | "array";

/** Kinds of C++ symbol the generator emits. */
export type CppKind = "struct" | "enum class";

/** One extracted field of a model (the parser fills these out in Phase 3). */
export interface FieldSchema {
  name: string;
  /** Element type name: "string" | "number" | "boolean" | <enum/model name>. */
  tsType: string;
  category: FieldCategory;
  optional: boolean; // `x?: T`     -> std::optional<...>
  isArray: boolean; //  `T[]`/Array -> std::vector<...>
}

/** An extracted model: an interface/type alias (struct) or enum (enum class). */
export interface ModelSchema {
  name: string;
  cppKind: CppKind;
  fields: FieldSchema[];
}

/** Stable TS -> C++ primitive mapping. C++ `double` mirrors JS `number`. */
export const PRIMITIVE_TO_CPP: Record<SupportedPrimitive, string> = {
  string: "std::string",
  number: "double",
  boolean: "bool",
};

/** Constructs that are knowingly rejected, with a one-line reason for errors. */
export const REJECTED_CONSTRUCTS: Record<string, string> = {
  union: "ambiguous storage; pick a single type",
  intersection: "flatten into one interface instead",
  generic: "no template synthesis except Record<K, V>",
  tuple: "use a named nested struct",
  indexSignature: "use Record<K, V> instead",
  function: "data models only — no methods",
  any: "type erasure breaks the C++ contract",
  unknown: "type erasure breaks the C++ contract",
};

/** Reduce a supported field to its C++ element type (before container wrap). */
export function elementToCpp(tsType: string): string {
  return PRIMITIVE_TO_CPP[tsType as SupportedPrimitive] ?? tsType;
}

/** Full TS -> C++ type for a field, applying optional/array containers. */
export function fieldToCpp(f: FieldSchema): string {
  let t = elementToCpp(f.tsType);
  if (f.isArray) t = `std::vector<${t}>`;
  if (f.optional) t = `std::optional<${t}>`;
  return t;
}
