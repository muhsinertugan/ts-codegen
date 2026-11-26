// ===========================================================================
// The Swift runtime that generated Swift code uses, written once per app:
//   TsCodegen.swift  decoding the Foundation values React Native passes, Tuple2...,
//                    Box, JSONValue, TypedPromise, TsCodegenError.
//                    "@@" is replaced by swift.prefix.
// The raw strings below are that source, verbatim.
// ===========================================================================
#include "generator/platform_emitters.hpp"
#include "platform_common.hpp"

namespace ts_codegen
{
    using platform::swiftFileHeader;

    std::string generateSwiftRuntime(const SwiftOptions &options)
    {
        const std::string P = options.prefix;
        std::string text = R"SW(/// A JS value that doesn't match the TypeScript type; `path` names where ("Order.lines[2].sku").
public struct @@TsCodegenError: Error, CustomStringConvertible {
    public let path: String
    public let reason: String
    public init(path: String, reason: String) { self.path = path; self.reason = reason }
    public var description: String { "\(path): \(reason)" }
}

/// Reads the Foundation values React Native passes (NSDictionary, NSArray,
/// NSString, NSNumber, NSNull). No React Native dependency.
public enum @@TsCodegen {
    public static func at(_ path: String, _ key: String) -> String { "\(path).\(key)" }
    public static func at(_ path: String, _ index: Int) -> String { "\(path)[\(index)]" }

    public static func isNull(_ value: Any?) -> Bool { value == nil || value is NSNull }

    /// true/false arrive as NSNumber too; only a CFBoolean is a boolean.
    public static func isBool(_ value: Any?) -> Bool {
        guard let n = value as? NSNumber else { return false }
        return CFGetTypeID(n) == CFBooleanGetTypeID()
    }

    public static func isNumber(_ value: Any?) -> Bool { value is NSNumber && !isBool(value) }

    public static func describe(_ value: Any?) -> String {
        if isNull(value) { return "null" }
        if isBool(value) { return "a boolean (\((value as! NSNumber).boolValue))" }
        if isNumber(value) { return "a number (\(value!))" }
        if let s = value as? String { return "a string (\"\(s)\")" }
        if value is NSArray { return "an array" }
        if value is NSDictionary { return "an object" }
        return "\(type(of: value!))"
    }

    public static func object(_ value: Any?, _ path: String) throws -> NSDictionary {
        guard let m = value as? NSDictionary else {
            throw @@TsCodegenError(path: path, reason: "expected an object, got \(describe(value))")
        }
        return m
    }

    // Leaf readers. Each also comes as (parent, key) and (parent, index): the
    // generated code passes the path in parts so that it's only built when a
    // value is wrong, not for every field read.
    public static func string(_ value: Any?, _ path: @autoclosure () -> String) throws -> String {
        guard let s = value as? String else { throw expected("a string", value, path()) }
        return s
    }
    public static func string(_ value: Any?, _ parent: String, _ key: String) throws -> String { try string(value, at(parent, key)) }
    public static func string(_ value: Any?, _ parent: String, _ index: Int) throws -> String { try string(value, at(parent, index)) }

    public static func number(_ value: Any?, _ path: @autoclosure () -> String) throws -> Double {
        guard isNumber(value), let n = value as? NSNumber else { throw expected("a number", value, path()) }
        return n.doubleValue
    }
    public static func number(_ value: Any?, _ parent: String, _ key: String) throws -> Double { try number(value, at(parent, key)) }
    public static func number(_ value: Any?, _ parent: String, _ index: Int) throws -> Double { try number(value, at(parent, index)) }

    public static func bool(_ value: Any?, _ path: @autoclosure () -> String) throws -> Bool {
        guard isBool(value), let n = value as? NSNumber else { throw expected("a boolean", value, path()) }
        return n.boolValue
    }
    public static func bool(_ value: Any?, _ parent: String, _ key: String) throws -> Bool { try bool(value, at(parent, key)) }
    public static func bool(_ value: Any?, _ parent: String, _ index: Int) throws -> Bool { try bool(value, at(parent, index)) }

    public static func stringOrNumber(_ value: Any?, _ path: @autoclosure () -> String) throws -> Any {
        if let s = value as? String { return s }
        if isNumber(value), let n = value as? NSNumber { return n.doubleValue }
        throw expected("a string or a number", value, path())
    }
    public static func stringOrNumber(_ value: Any?, _ parent: String, _ key: String) throws -> Any { try stringOrNumber(value, at(parent, key)) }
    public static func stringOrNumber(_ value: Any?, _ parent: String, _ index: Int) throws -> Any { try stringOrNumber(value, at(parent, index)) }

    // Integer brands: a whole number in range (int64: what a JS number holds exactly).
    public static func int32(_ value: Any?, _ path: @autoclosure () -> String) throws -> Swift.Int32 {
        Swift.Int32(try integer(value, -2147483648, 2147483647, path()))
    }
    public static func int32(_ value: Any?, _ parent: String, _ key: String) throws -> Swift.Int32 { try int32(value, at(parent, key)) }
    public static func int32(_ value: Any?, _ parent: String, _ index: Int) throws -> Swift.Int32 { try int32(value, at(parent, index)) }
    public static func int64(_ value: Any?, _ path: @autoclosure () -> String) throws -> Swift.Int64 {
        Swift.Int64(try integer(value, -9007199254740991, 9007199254740991, path()))
    }
    public static func int64(_ value: Any?, _ parent: String, _ key: String) throws -> Swift.Int64 { try int64(value, at(parent, key)) }
    public static func int64(_ value: Any?, _ parent: String, _ index: Int) throws -> Swift.Int64 { try int64(value, at(parent, index)) }

    static func integer(_ value: Any?, _ min: Double, _ max: Double, _ path: @autoclosure () -> String) throws -> Double {
        guard isNumber(value), let n = value as? NSNumber else { throw expected("an integer", value, path()) }
        let d = n.doubleValue
        guard d >= min, d <= max, d == d.rounded() else {
            throw @@TsCodegenError(path: path(), reason: "expected an integer between \(Swift.Int64(min)) and \(Swift.Int64(max)), got \(describe(value))")
        }
        return d
    }

    static func expected(_ what: String, _ value: Any?, _ path: String) -> @@TsCodegenError {
        @@TsCodegenError(path: path, reason: "expected \(what), got \(describe(value))")
    }

    public static func numberOrString(_ key: String) -> Any { Double(key) ?? key }

    /// A required key must be present (its value may still be null for `T | null`).
    public static func required(_ map: NSDictionary, _ key: NSString, _ path: String) throws -> Any? {
        guard let v = map.object(forKey: key) else { throw @@TsCodegenError(path: at(path, key as String), reason: "required field is missing") }
        return v
    }

    /// Absent and null both mean "no value".
    public static func optional<T>(_ value: Any?, _ decode: (Any) throws -> T) rethrows -> T? {
        guard !isNull(value), let v = value else { return nil }
        return try decode(v)
    }

    /// `decode` gets each element with the array's path and its index.
    public static func list<T>(_ value: Any?, _ path: String, _ decode: (Any?, String, Int) throws -> T) throws -> [T] {
        guard let a = value as? NSArray else { throw @@TsCodegenError(path: path, reason: "expected an array, got \(describe(value))") }
        var out: [T] = []
        out.reserveCapacity(a.count)
        for i in 0..<a.count { out.append(try decode(a[i], path, i)) }
        return out
    }

    public static func tuple<T>(_ value: Any?, _ path: String, _ size: Int, _ build: ([Any], String) throws -> T) throws -> T {
        guard let a = value as? [Any] else {
            throw @@TsCodegenError(path: path, reason: "expected an array of \(size) (tuple), got \(describe(value))")
        }
        guard a.count == size else {
            throw @@TsCodegenError(path: path, reason: "expected an array of \(size) elements (tuple), got \(a.count)")
        }
        return try build(a, path)
    }

    /// A tuple with optional ([A, B?]) or rest ([A, ...B[]]) elements: `max` -1 means no limit.
    public static func tuple<T>(_ value: Any?, _ path: String, _ min: Int, _ max: Int, _ build: ([Any], String) throws -> T) throws -> T {
        guard let a = value as? [Any] else {
            throw @@TsCodegenError(path: path, reason: "expected an array (tuple), got \(describe(value))")
        }
        guard a.count >= min, max < 0 || a.count <= max else {
            throw @@TsCodegenError(path: path, reason: "expected an array of \(max < 0 ? "at least \(min)" : "\(min) to \(max)") elements (tuple), got \(a.count)")
        }
        return try build(a, path)
    }

    /// The rest of a tuple's array from `from` on; `decode` gets each element with the tuple's path and its index.
    public static func rest<T>(_ list: [Any], _ from: Int, _ path: String, _ decode: (Any?, String, Int) throws -> T) throws -> [T] {
        var out: [T] = []
        if list.count > from {
            out.reserveCapacity(list.count - from)
            for i in from..<list.count { out.append(try decode(list[i], path, i)) }
        }
        return out
    }

    /// A tuple's array: trailing empty optional elements (from `required` on) are left off; `rest` continues it.
    public static func tupleOut(_ items: [Any?], _ required: Int, _ rest: [Any]?) -> NSArray {
        var end = items.count
        if rest?.isEmpty ?? true {
            while end > required && items[end - 1] == nil { end -= 1 }
        }
        let out = NSMutableArray(capacity: end + (rest?.count ?? 0))
        for i in 0..<end { out.add(items[i] ?? NSNull()) }
        for e in rest ?? [] { out.add(e) }
        return out
    }

    /// The entries of an object; JSON object keys are always strings.
    static func entries(_ value: Any?, _ path: String) throws -> [(String, Any)] {
        let m = try object(value, path)
        var out: [(String, Any)] = []
        out.reserveCapacity(m.count)
        for (k, e) in m { out.append(("\(k)", e)) }
        return out
    }

    /// `decode` gets each value with the object's path and its key.
    public static func stringMap<V>(_ value: Any?, _ path: String, _ decode: (Any?, String, String) throws -> V) throws -> [String: V] {
        var out: [String: V] = [:]
        for (k, e) in try entries(value, path) { out[k] = try decode(e, path, k) }
        return out
    }

    public static func numberMap<V>(_ value: Any?, _ path: String, _ decode: (Any?, String, String) throws -> V) throws -> [Double: V] {
        var out: [Double: V] = [:]
        for (k, e) in try entries(value, path) { out[try keyNumber(k, at(path, k))] = try decode(e, path, k) }
        return out
    }

    public static func enumMap<K: Hashable, V>(_ value: Any?, _ path: String, _ key: (String, String) throws -> K,
                                               _ decode: (Any?, String, String) throws -> V) throws -> [K: V] {
        var out: [K: V] = [:]
        for (k, e) in try entries(value, path) { out[try key(k, at(path, k))] = try decode(e, path, k) }
        return out
    }

    /// An array as an NSArray, so React Native reads it without converting it.
    public static func array<T>(_ list: [T], _ value: (T) -> Any) -> NSArray {
        let out = NSMutableArray(capacity: list.count)
        for e in list { out.add(value(e)) }
        return out
    }

    public static func encodeMap<K, V>(_ map: [K: V], _ key: (K) -> String, _ value: (V) -> Any) -> NSDictionary {
        let out = NSMutableDictionary(capacity: map.count)
        for (k, v) in map { out[key(k)] = value(v) }
        return out
    }

    /// JS turns a number key into its shortest text ("1", "1.5").
    public static func numberKey(_ key: Double) -> String {
        key == key.rounded() && abs(key) < 1e15 ? String(Int64(key)) : String(key)
    }

    public static func anyKey(_ key: Any) -> String {
        if let d = key as? Double { return numberKey(d) }
        return "\(key)"
    }

    public static func keyNumber(_ key: String, _ path: String) throws -> Double {
        guard let d = Double(key) else { throw @@TsCodegenError(path: path, reason: "Record key \"\(key)\" is not a number") }
        return d
    }

    public static func sameValue(_ a: Any?, _ b: Any) -> Bool {
        if isBool(a) || isBool(b) { return isBool(a) && isBool(b) && (a as! NSNumber).boolValue == (b as! NSNumber).boolValue }
        if isNumber(a), isNumber(b) { return (a as! NSNumber).doubleValue == (b as! NSNumber).doubleValue }
        if let x = a as? String, let y = b as? String { return x == y }
        return false
    }

    public static func constant(_ map: NSDictionary, _ key: NSString, _ expected: Any, _ path: String) throws {
        let actual = try required(map, key, path)
        if !sameValue(actual, expected) {
            throw @@TsCodegenError(path: at(path, key as String), reason: "expected \(expected), got \(describe(actual))")
        }
    }

    public static func orNull(_ value: Any?) -> Any { value ?? NSNull() }

    /// React Native callbacks fire once; a second call is logged instead of crashing.
    public static func once(_ method: String, _ name: String, _ callback: @escaping ([Any]) -> Void) -> ([Any]) -> Void {
        let lock = NSLock()
        var used = false
        return { args in
            lock.lock()
            let first = !used
            used = true
            lock.unlock()
            if first { callback(args) } else {
                NSLog("TsCodegen %@: callback '%@' called more than once; use an event for repeated notifications", method, name)
            }
        }
    }
}

/// A heap-allocated value: lets a struct (indirectly) contain itself.
public final class @@Box<T> {
    public let value: T
    public init(_ value: T) { self.value = value }
}

extension @@Box: Equatable where T: Equatable {
    public static func == (a: @@Box<T>, b: @@Box<T>) -> Bool { a.value == b.value }
}

public struct @@Tuple2<A, B> {
    public var first: A, second: B
    public init(_ first: A, _ second: B) { self.first = first; self.second = second }
}
extension @@Tuple2: Equatable where A: Equatable, B: Equatable {}

public struct @@Tuple3<A, B, C> {
    public var first: A, second: B, third: C
    public init(_ first: A, _ second: B, _ third: C) { self.first = first; self.second = second; self.third = third }
}
extension @@Tuple3: Equatable where A: Equatable, B: Equatable, C: Equatable {}

public struct @@Tuple4<A, B, C, D> {
    public var first: A, second: B, third: C, fourth: D
    public init(_ first: A, _ second: B, _ third: C, _ fourth: D) {
        self.first = first; self.second = second; self.third = third; self.fourth = fourth
    }
}
extension @@Tuple4: Equatable where A: Equatable, B: Equatable, C: Equatable, D: Equatable {}

/// `unknown` / `any`: any JSON-shaped value.
public indirect enum @@JSONValue: Equatable {
    case null
    case bool(Bool)
    case number(Double)
    case string(String)
    case array([@@JSONValue])
    case object([String: @@JSONValue])

    public static func fromJs(_ value: Any?, _ path: String) throws -> @@JSONValue {
        if @@TsCodegen.isNull(value) { return .null }
        if @@TsCodegen.isBool(value) { return .bool((value as! NSNumber).boolValue) }
        if @@TsCodegen.isNumber(value) { return .number((value as! NSNumber).doubleValue) }
        if let s = value as? String { return .string(s) }
        if let a = value as? [Any] { return .array(try a.enumerated().map { i, e in try fromJs(e, @@TsCodegen.at(path, i)) }) }
        if let m = value as? [String: Any] {
            var out: [String: @@JSONValue] = [:]
            for (k, e) in m { out[k] = try fromJs(e, @@TsCodegen.at(path, k)) }
            return .object(out)
        }
        throw @@TsCodegenError(path: path, reason: "not a JSON value: \(@@TsCodegen.describe(value))")
    }

    public func toJs() -> Any {
        switch self {
        case .null: return NSNull()
        case .bool(let b): return b
        case .number(let n): return n
        case .string(let s): return s
        case .array(let a): return a.map { $0.toJs() }
        case .object(let m): return m.mapValues { $0.toJs() }
        }
    }
}

/// A Promise resolved with a typed value.
public final class @@TypedPromise<T> {
    private let resolveBlock: (Any?) -> Void
    private let rejectBlock: (String?, String?, Error?) -> Void
    private let encode: (T) -> Any

    public init(resolve: @escaping (Any?) -> Void, reject: @escaping (String?, String?, Error?) -> Void,
                encode: @escaping (T) -> Any) {
        resolveBlock = resolve
        rejectBlock = reject
        self.encode = encode
    }

    public func resolve(_ value: T) { resolveBlock(encode(value)) }
    public func reject(_ code: String, _ message: String, _ error: Error? = nil) { rejectBlock(code, message, error) }
}

/// Promise<void>: resolve without a value.
public extension @@TypedPromise where T == Void {
    func resolve() { resolve(()) }
}
)SW";
        std::string out;
        for (std::size_t i = 0; i < text.size(); ++i)
        {
            if (text.compare(i, 2, "@@") == 0)
            {
                out += P;
                ++i;
            }
            else
                out += text[i];
        }
        return swiftFileHeader("the ts-codegen runtime") + out;
    }

} // namespace ts_codegen
