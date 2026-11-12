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
import com.facebook.react.bridge.ReadableType
import java.util.concurrent.atomic.AtomicBoolean

/** The React Native side of the generated adapters. */
object TsCodegenRN {
    const val TAG = "TsCodegen"

    /**
     * ReadableMap / ReadableArray -> the Map / List the generated models read.
     * A read-only view, not a copy: each value is read from React Native when
     * the model asks for it, as hand-written ReadableMap code would.
     */
    fun plain(value: Any?): Any? = when (value) {
        is ReadableMap -> RnMap(value)
        is ReadableArray -> RnList(value)
        else -> value
    }

    private fun read(type: ReadableType, map: ReadableMap?, array: ReadableArray?, key: String, index: Int): Any? = when (type) {
        ReadableType.Null -> null
        ReadableType.Boolean -> if (map != null) map.getBoolean(key) else array!!.getBoolean(index)
        ReadableType.Number -> if (map != null) map.getDouble(key) else array!!.getDouble(index)
        ReadableType.String -> if (map != null) map.getString(key) else array!!.getString(index)
        ReadableType.Map -> (if (map != null) map.getMap(key) else array!!.getMap(index))?.let(::RnMap)
        ReadableType.Array -> (if (map != null) map.getArray(key) else array!!.getArray(index))?.let(::RnList)
    }

    private class RnMap(private val map: ReadableMap) : AbstractMap<String, Any?>() {
        override fun containsKey(key: String): Boolean = map.hasKey(key)
        override fun get(key: String): Any? = if (map.hasKey(key)) read(map.getType(key), map, null, key, 0) else null
        override val entries: Set<Map.Entry<String, Any?>> by lazy {
            val out = LinkedHashMap<String, Any?>()
            val keys = map.keySetIterator()
            while (keys.hasNextKey()) {
                val key = keys.nextKey()
                out[key] = get(key)
            }
            out.entries
        }
    }

    private class RnList(private val array: ReadableArray) : AbstractList<Any?>() {
        override val size: Int get() = array.size()
        override fun get(index: Int): Any? = read(array.getType(index), null, array, "", index)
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

/** Promise<void>: resolve without a value. */
fun TypedPromise<Unit>.resolve() = resolve(Unit)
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

    // Leaf readers. Each also comes as (parent, key) and (parent, index): the
    // generated code passes the path in parts so that it's only built when a
    // value is wrong, not for every field read.
    fun string(value: Any?, path: String): String = value as? String ?: throw expected("a string", value, path)
    fun string(value: Any?, parent: String, key: String): String = value as? String ?: throw expected("a string", value, at(parent, key))
    fun string(value: Any?, parent: String, index: Int): String = value as? String ?: throw expected("a string", value, at(parent, index))

    fun number(value: Any?, path: String): Double = (value as? Number)?.toDouble() ?: throw expected("a number", value, path)
    fun number(value: Any?, parent: String, key: String): Double =
        (value as? Number)?.toDouble() ?: throw expected("a number", value, at(parent, key))
    fun number(value: Any?, parent: String, index: Int): Double =
        (value as? Number)?.toDouble() ?: throw expected("a number", value, at(parent, index))

    fun boolean(value: Any?, path: String): Boolean = value as? Boolean ?: throw expected("a boolean", value, path)
    fun boolean(value: Any?, parent: String, key: String): Boolean = value as? Boolean ?: throw expected("a boolean", value, at(parent, key))
    fun boolean(value: Any?, parent: String, index: Int): Boolean = value as? Boolean ?: throw expected("a boolean", value, at(parent, index))

    fun stringOrNumber(value: Any?, path: String): Any = when (value) {
        is String -> value
        is Number -> value.toDouble()
        else -> throw expected("a string or a number", value, path)
    }
    fun stringOrNumber(value: Any?, parent: String, key: String): Any =
        if (value is String || value is Number) stringOrNumber(value, parent) else throw expected("a string or a number", value, at(parent, key))
    fun stringOrNumber(value: Any?, parent: String, index: Int): Any =
        if (value is String || value is Number) stringOrNumber(value, parent) else throw expected("a string or a number", value, at(parent, index))

    /** An `unknown` value as plain Map / List / String / Double / Boolean / null (copying any view). */
    fun json(value: Any?): Any? = when (value) {
        is Map<*, *> -> value.entries.associate { (k, v) -> k.toString() to json(v) }
        is List<*> -> value.map(::json)
        else -> value
    }

    // Integer brands: a whole number in range (int64: what a JS number holds exactly).
    fun int32(value: Any?, path: String): Int = integer(value, -2147483648.0, 2147483647.0) { path }.toInt()
    fun int32(value: Any?, parent: String, key: String): Int = integer(value, -2147483648.0, 2147483647.0) { at(parent, key) }.toInt()
    fun int32(value: Any?, parent: String, index: Int): Int = integer(value, -2147483648.0, 2147483647.0) { at(parent, index) }.toInt()
    fun int64(value: Any?, path: String): Long = integer(value, -9007199254740991.0, 9007199254740991.0) { path }.toLong()
    fun int64(value: Any?, parent: String, key: String): Long = integer(value, -9007199254740991.0, 9007199254740991.0) { at(parent, key) }.toLong()
    fun int64(value: Any?, parent: String, index: Int): Long = integer(value, -9007199254740991.0, 9007199254740991.0) { at(parent, index) }.toLong()

    inline fun integer(value: Any?, min: Double, max: Double, path: () -> String): Double {
        val d = (value as? Number)?.toDouble() ?: throw expected("an integer", value, path())
        if (d < min || d > max || d != Math.rint(d))
            throw TsCodegenException(path(), "expected an integer between ${min.toLong()} and ${max.toLong()}, got ${describe(value)}")
        return d
    }

    fun expected(what: String, value: Any?, path: String) = TsCodegenException(path, "expected $what, got ${describe(value)}")

    /** A required key must be present (its value may still be null for `T | null`). */
    fun required(map: Map<String, Any?>, key: String, path: String): Any? =
        if (map.containsKey(key)) map[key] else throw TsCodegenException(at(path, key), "required field is missing")

    /** Absent and null both mean "no value". */
    inline fun <T> optional(value: Any?, decode: (Any) -> T): T? = if (value == null) null else decode(value)

    /** `decode` gets each element with the array's path and its index. */
    inline fun <T> list(value: Any?, path: String, decode: (Any?, String, Int) -> T): List<T> {
        val list = value as? List<*> ?: throw TsCodegenException(path, "expected an array, got ${describe(value)}")
        val out = ArrayList<T>(list.size)
        for (i in list.indices) out.add(decode(list[i], path, i))
        return out
    }

    fun tuple(value: Any?, path: String, size: Int): List<Any?> {
        val list = value as? List<*> ?: throw TsCodegenException(path, "expected an array of $size (tuple), got ${describe(value)}")
        if (list.size != size) throw TsCodegenException(path, "expected an array of $size elements (tuple), got ${list.size}")
        return list
    }

    inline fun <T> tuple(value: Any?, path: String, size: Int, build: (List<Any?>, String) -> T): T = build(tuple(value, path, size), path)

    /** A tuple with optional ([A, B?]) or rest ([A, ...B[]]) elements: `max` -1 means no limit. */
    inline fun <T> tuple(value: Any?, path: String, min: Int, max: Int, build: (List<Any?>, String) -> T): T {
        val list = value as? List<*> ?: throw TsCodegenException(path, "expected an array (tuple), got ${describe(value)}")
        if (list.size < min || (max >= 0 && list.size > max))
            throw TsCodegenException(path, "expected an array of ${if (max < 0) "at least $min" else "$min to $max"} elements (tuple), got ${list.size}")
        return build(list, path)
    }

    /** The rest of a tuple's array from `from` on; `decode` gets each element with the tuple's path and its index. */
    inline fun <T> rest(list: List<Any?>, from: Int, path: String, decode: (Any?, String, Int) -> T): List<T> {
        val out = ArrayList<T>(maxOf(0, list.size - from))
        for (i in from until list.size) out.add(decode(list[i], path, i))
        return out
    }

    /** A tuple's array: trailing empty optional elements (from `required` on) are left off; `rest` continues it. */
    fun tupleOut(items: List<Any?>, required: Int, rest: List<Any?>?): List<Any?> {
        if (rest != null && rest.isNotEmpty()) return items + rest
        var end = items.size
        while (end > required && items[end - 1] == null) end--
        return items.subList(0, end).toList()
    }

    /** `decode` gets each value with the object's path and its key. */
    inline fun <V> stringMap(value: Any?, path: String, decode: (Any?, String, String) -> V): Map<String, V> =
        obj(value, path).entries.associate { (k, e) -> k to decode(e, path, k) }

    inline fun <V> numberMap(value: Any?, path: String, decode: (Any?, String, String) -> V): Map<Double, V> =
        obj(value, path).entries.associate { (k, e) -> keyNumber(k, at(path, k)) to decode(e, path, k) }

    inline fun <K, V> enumMap(value: Any?, path: String, key: (String, String) -> K, decode: (Any?, String, String) -> V): Map<K, V> =
        obj(value, path).entries.associate { (k, e) -> key(k, at(path, k)) to decode(e, path, k) }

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
