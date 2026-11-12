// ===========================================================================
// The Kotlin runtime that generated Kotlin code uses, written once per app:
//   TsCodegenRN.kt  conversions to and from React Native's ReadableMap, Promise
//                   and Callback; TypedPromise
//   TsCodegen.kt    readers for JSON-like values, Tuple2..., Box,
//                   TsCodegenException
// The raw strings below are that source, verbatim.
// ===========================================================================
#include "generator/platform_emitters.hpp"
#include "platform_common.hpp"

namespace ts_codegen
{
    using platform::kotlinFileHeader;

    std::string generateKotlinRnRuntime(const KotlinOptions &options)
    {
        return kotlinFileHeader(options.package, "the ts-codegen runtime") + R"KT(import android.util.Log
import com.facebook.react.bridge.Arguments
import com.facebook.react.bridge.Callback
import com.facebook.react.bridge.Promise
import com.facebook.react.bridge.ReadableArray
import com.facebook.react.bridge.ReadableMap
import java.util.concurrent.atomic.AtomicBoolean

/** The React Native side of the generated adapters. */
object TsCodegenRN {
    const val TAG = "TsCodegen"

    /** ReadableMap / ReadableArray -> the plain values the generated models read. */
    fun plain(value: Any?): Any? = when (value) {
        is ReadableMap -> value.toHashMap()
        is ReadableArray -> value.toArrayList()
        else -> value
    }

    /** Plain values -> what React Native sends to JS (WritableMap / WritableArray). */
    @Suppress("UNCHECKED_CAST")
    fun toRn(value: Any?): Any? = when (value) {
        is Map<*, *> -> Arguments.makeNativeMap(value as Map<String, Any?>)
        is List<*> -> Arguments.makeNativeArray(value)
        else -> value
    }

    /**
     * React Native callbacks fire once; a second call is logged instead of
     * crashing (a repeated notification should be an event).
     */
    fun once(callback: Callback?, method: String, name: String): (Array<Any?>) -> Unit {
        val cb = callback ?: throw TsCodegenException(name, "required callback is missing")
        val used = AtomicBoolean(false)
        return { args ->
            if (used.compareAndSet(false, true)) cb.invoke(*args)
            else Log.w(TAG, "$method: callback '$name' called more than once; use an event for repeated notifications")
        }
    }
}

/** A Promise resolved with a typed value. */
class TypedPromise<T>(private val promise: Promise, private val encode: (T) -> Any?) {
    fun resolve(value: T) = promise.resolve(TsCodegenRN.toRn(encode(value)))
    fun reject(code: String, message: String, error: Throwable? = null) = promise.reject(code, message, error)
}
)KT";
    }

    std::string generateKotlinRuntime(const KotlinOptions &options)
    {
        return kotlinFileHeader(options.package, "the ts-codegen runtime") + R"KT(/** A JS value that doesn't match the TypeScript type; `path` names where ("Order.lines[2].sku"). */
class TsCodegenException(val path: String, val reason: String) : IllegalArgumentException("$path: $reason")

data class Tuple2<A, B>(val first: A, val second: B)
data class Tuple3<A, B, C>(val first: A, val second: B, val third: C)
data class Tuple4<A, B, C, D>(val first: A, val second: B, val third: C, val fourth: D)
data class Tuple5<A, B, C, D, E>(val first: A, val second: B, val third: C, val fourth: D, val fifth: E)
data class Tuple6<A, B, C, D, E, F>(val first: A, val second: B, val third: C, val fourth: D, val fifth: E, val sixth: F)

/**
 * Reads the plain values ReadableMap.toHashMap() / ReadableArray.toArrayList()
 * produce (Map, List, String, Double, Boolean, null). Plain Kotlin: no React Native.
 */
object TsCodegen {
    fun at(path: String, key: String) = "$path.$key"
    fun at(path: String, index: Int) = "$path[$index]"

    fun describe(value: Any?): String = when (value) {
        null -> "null"
        is String -> "a string (\"$value\")"
        is Boolean -> "a boolean ($value)"
        is Number -> "a number ($value)"
        is List<*> -> "an array"
        is Map<*, *> -> "an object"
        else -> value::class.java.simpleName
    }

    @Suppress("UNCHECKED_CAST")
    fun obj(value: Any?, path: String): Map<String, Any?> =
        value as? Map<String, Any?> ?: throw TsCodegenException(path, "expected an object, got ${describe(value)}")

    fun string(value: Any?, path: String): String =
        value as? String ?: throw TsCodegenException(path, "expected a string, got ${describe(value)}")

    fun number(value: Any?, path: String): Double =
        (value as? Number)?.toDouble() ?: throw TsCodegenException(path, "expected a number, got ${describe(value)}")

    fun boolean(value: Any?, path: String): Boolean =
        value as? Boolean ?: throw TsCodegenException(path, "expected a boolean, got ${describe(value)}")

    fun stringOrNumber(value: Any?, path: String): Any = when (value) {
        is String -> value
        is Number -> value.toDouble()
        else -> throw TsCodegenException(path, "expected a string or a number, got ${describe(value)}")
    }

    /** A required key must be present (its value may still be null for `T | null`). */
    fun required(map: Map<String, Any?>, key: String, path: String): Any? =
        if (map.containsKey(key)) map[key] else throw TsCodegenException(at(path, key), "required field is missing")

    /** Absent and null both mean "no value". */
    inline fun <T> optional(value: Any?, decode: (Any) -> T): T? = if (value == null) null else decode(value)

    inline fun <T> list(value: Any?, path: String, decode: (Any?, String) -> T): List<T> {
        val list = value as? List<*> ?: throw TsCodegenException(path, "expected an array, got ${describe(value)}")
        return list.mapIndexed { i, e -> decode(e, at(path, i)) }
    }

    fun tuple(value: Any?, path: String, size: Int): List<Any?> {
        val list = value as? List<*> ?: throw TsCodegenException(path, "expected an array of $size (tuple), got ${describe(value)}")
        if (list.size != size) throw TsCodegenException(path, "expected an array of $size elements (tuple), got ${list.size}")
        return list
    }

    inline fun <T> tuple(value: Any?, path: String, size: Int, build: (List<Any?>) -> T): T = build(tuple(value, path, size))

    inline fun <V> stringMap(value: Any?, path: String, decode: (Any?, String) -> V): Map<String, V> =
        obj(value, path).entries.associate { (k, e) -> k to decode(e, at(path, k)) }

    inline fun <V> numberMap(value: Any?, path: String, decode: (Any?, String) -> V): Map<Double, V> =
        obj(value, path).entries.associate { (k, e) -> keyNumber(k, at(path, k)) to decode(e, at(path, k)) }

    inline fun <K, V> enumMap(value: Any?, path: String, key: (String, String) -> K, decode: (Any?, String) -> V): Map<K, V> =
        obj(value, path).entries.associate { (k, e) -> key(k, at(path, k)) to decode(e, at(path, k)) }

    /** JS turns a number key into its shortest text ("1", "1.5"). */
    fun numberKey(key: Double): String =
        if (key == Math.floor(key) && !key.isInfinite() && Math.abs(key) < 1e15) key.toLong().toString() else key.toString()

    fun anyKey(key: Any): String = if (key is Double) numberKey(key) else key.toString()

    fun keyNumber(key: String, path: String): Double =
        key.toDoubleOrNull() ?: throw TsCodegenException(path, "Record key \"$key\" is not a number")

    /** Numbers compare by value (JSON gives Int, React Native gives Double). */
    fun sameValue(a: Any?, b: Any?): Boolean =
        if (a is Number && b is Number) a.toDouble() == b.toDouble() else a == b

    fun constant(map: Map<String, Any?>, key: String, expected: Any, path: String) {
        val actual = required(map, key, path)
        if (!sameValue(actual, expected)) throw TsCodegenException(at(path, key), "expected $expected, got ${describe(actual)}")
    }
}
)KT";
    }

} // namespace ts_codegen
