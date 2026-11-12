// ===========================================================================
// Supported Subset of TypeScript (The Contract)
// ===========================================================================
// What the generator (cpp/src/generator) accepts and how each construct maps
// to C++17. Anything it can't represent faithfully is rejected with a reason
// (see REJECTED_CONSTRUCTS), so generated C++ is never silently wrong.
//
//   TS construct                                ->  C++17
//   ----------------------------------------------------------------------------
//   interface / type alias of an object type    ->  struct
//   extends, A & B, inline { ... }              ->  struct (flattened / synthesized)
//   Partial/Required/Readonly/Pick/Omit, mapped ->  struct
//   enum / const enum (computed members too)    ->  enum class (TS wire values)
//   "a" | "b", 1 | 2, `${A}-${B}`, keyof T,
//     (typeof X)[keyof typeof X], Exclude, ...  ->  enum class
//   kind: "circle" (single literal)             ->  static constexpr constant
//   string / number / boolean                   ->  std::string / double / bool
//   T[] / Array<T> / readonly T[] (any depth)   ->  std::vector<T>
//   [A, B]                                      ->  models::support::Tuple<A, B>
//   Record<K, V>, { [k: K]: V }                 ->  std::unordered_map / std::map
//   x?: T, T | undefined                        ->  std::optional<T> (omitted when empty)
//   T | null                                    ->  std::optional<T> (sent as null)
//   A | B (discriminated, or distinct kinds)    ->  std::variant<A, B>
//   interface Page<T>                           ->  template <typename T> struct Page
//   type ID = string, branded primitives        ->  using ID = std::string
//   recursive members                           ->  models::support::Box<T>
//   unknown / any / object                      ->  nlohmann::json
//   import { X } from "./x"                     ->  #include "x.hpp"
//
// The schema types below mirror the original flat schema the gold-standard
// models were written against (model-schemas.ts); the C++ generator itself now
// works on a recursive TypeRef (cpp/include/generator/schema.hpp).
// ===========================================================================

/** Primitive TS types the parser is allowed to see. */
export const SUPPORTED_PRIMITIVES = ["string", "number", "boolean"] as const;
export type SupportedPrimitive = (typeof SUPPORTED_PRIMITIVES)[number];

/** TS surface a single field may be reduced to after extraction. */
export type FieldCategory = "primitive" | "enum" | "model" | "array" | "map";

/** Kinds of C++ symbol the generator emits. */
export type CppKind = "struct" | "enum class";

/** One extracted field of a model (the parser fills these out in Phase 3). */
export interface FieldSchema {
  name: string;
  /** Element type name (the V of a Record): "string" | "number" | "boolean" | <enum/model name>. */
  tsType: string;
  category: FieldCategory;
  optional: boolean; // `x?: T`     -> std::optional<...>
  isArray: boolean; //  `T[]`/Array -> std::vector<...>
  /** Record<K, V> only: the K type ("string" | "number" | <enum name>). */
  keyType?: string;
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
  function: "data models only — callbacks belong in the TurboModule spec",
  date: "not a JSON/JSI value; use an ISO-8601 string or epoch milliseconds",
  mapOrSet: "a JS Map/Set becomes {} over JSON/JSI; use Record<K, V> / T[]",
  promise: "not data; model the resolved value",
  bigint: "doesn't survive JSON or the JS number type",
  class: "declare the data as an interface",
  conditionalType: "write out the type it resolves to",
  ambiguousUnion: "members that look the same on the wire can't be told apart",
  undiscriminatedObjectUnion: "needs a literal property (e.g. kind) in each member",
  recursiveAlias: "C++ aliases can't be recursive; use an interface or unknown",
  packageImport: "only relative imports of model files are supported",
};

/** Reduce a supported field to its C++ element type (before container wrap). */
export function elementToCpp(tsType: string): string {
  return PRIMITIVE_TO_CPP[tsType as SupportedPrimitive] ?? tsType;
}

/**
 * Full TS -> C++ type for a field, applying optional/array/map containers.
 * Mirrors fieldToCpp in cpp/src/generator/emitter.cpp exactly.
 */
export function fieldToCpp(f: FieldSchema): string {
  let t: string;
  if (f.category === "map") {
    if (f.keyType === undefined) throw new Error(`Record field "${f.name}" has no keyType`);
    // string/number keys are hashable -> unordered_map; enum keys use an ordered map.
    const hashable = f.keyType === "string" || f.keyType === "number";
    t = `${hashable ? "std::unordered_map" : "std::map"}<${elementToCpp(f.keyType)}, ${elementToCpp(f.tsType)}>`;
  } else {
    t = elementToCpp(f.tsType);
    if (f.isArray) t = `std::vector<${t}>`;
  }
  if (f.optional) t = `std::optional<${t}>`;
  return t;
}
