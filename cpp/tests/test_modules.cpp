// ===========================================================================
// Generator tests: TurboModule specs, Kotlin and Swift.
// Typed specs -> loose spec, typed wrapper, C++ base, provider, registry;
// Kotlin / Swift models and platform module adapters.
// The generated code is compiled and exercised for real by test_models.cpp,
// test_json.cpp, test_features.cpp and the RN bridging check.
// ===========================================================================
#include <gtest/gtest.h>

#include "test_support.hpp"

using namespace ts_codegen;
using namespace test_support;

// --- TurboModule specs -------------------------------------------------------------
// The generated C++ bases are compiled against RN's real codegen output by
// rn-spike/compile-check and run on device by the spike app.

namespace
{
    // Parses a typed spec named NativeTest.ts (+ a models file it imports).
    ProgramFile parseSpec(const std::string &spec)
    {
        const std::map<std::string, std::string> files = {
            {"specs/NativeTest.ts", spec},
            {"models/conf.ts", R"(
                export type Env = "prod" | "dev";
                export interface Options { id: string; env: Env; retries?: number; }
                export interface Event { at: number; }
                export type Mixed = string | number;
            )"},
        };
        return parseProgram({"specs/NativeTest.ts"}, [&](const std::string &p) -> std::optional<std::string>
                            {
                                const auto it = files.find(p);
                                if (it == files.end())
                                    return std::nullopt;
                                return it->second; })
            .front();
    }

    const char *kSpec = R"(
        import type {TurboModule} from 'react-native';
        import type {Options, Event, Env} from '../models/conf';
        export interface Spec extends TurboModule {
          start(options: Options, onEvent: (event: Event) => void, onDone: () => void, onUrl?: (url: string) => void): void;
          fetch(id: string): Promise<Options>;
          current(): Options | null;
          env(): Env;
          count(values: number[], strict: boolean | null): number;
        }
    )";
} // namespace

TEST(Modules, LowersTypedSpecMethods)
{
    const ProgramFile f = parseSpec(kSpec);
    ASSERT_TRUE(f.result.errors.empty()) << errorsOf(f.result);
    ASSERT_EQ(f.result.modules.size(), 1u);
    const ModuleSchema &m = f.result.modules[0];
    EXPECT_EQ(m.name, "NativeTest");
    ASSERT_EQ(m.methods.size(), 5u);
    const MethodSchema &start = m.methods[0];
    ASSERT_EQ(start.params.size(), 4u);
    EXPECT_EQ(typeToCpp(start.params[0].type), "Options");
    EXPECT_TRUE(start.params[1].callback);
    EXPECT_EQ(typeToCpp(start.params[1].callbackArgs[0]), "Event");
    EXPECT_TRUE(start.params[2].callback);
    EXPECT_TRUE(start.params[3].optional);
    EXPECT_FALSE(start.returns.has_value());
    EXPECT_TRUE(m.methods[1].promise);
    EXPECT_EQ(typeToCpp(*m.methods[2].returns), "std::optional<Options>");
    EXPECT_TRUE(m.methods[4].params[1].optional); // boolean | null
    EXPECT_EQ(f.result.includes, (std::vector<std::string>{"models/conf.ts"}));
}

TEST(Modules, GeneratesLooseSpecTypedWrapperAndCppBase)
{
    const ProgramFile f = parseSpec(kSpec);
    ASSERT_TRUE(f.result.errors.empty()) << errorsOf(f.result);
    const ModuleSchema &m = f.result.modules[0];
    // the lookup has to see the imported model types (as the CLI's does)
    SchemaLookup lookup = [&](const std::string &name) -> const ModelSchema *
    {
        static const std::vector<ModelSchema> models = parseModels(R"(
            export type Env = "prod" | "dev";
            export interface Options { id: string; env: Env; retries?: number; }
            export interface Event { at: number; }
        )");
        for (const ModelSchema &s : models)
            if (s.name == name)
                return &s;
        return nullptr;
    };

    const std::string loose = generateLooseSpecTs(m, lookup, "specs/NativeTest.ts");
    EXPECT_TRUE(has(loose, "start(options: Object, onEvent: (event: Object) => void, onDone: () => void, onUrl?: ((url: string) => void) | null): void;"));
    EXPECT_TRUE(has(loose, "fetch(id: string): Promise<Object>;"));
    EXPECT_TRUE(has(loose, "current(): Object | null;"));
    EXPECT_TRUE(has(loose, "env(): string;")); // a string-literal enum travels as a string
    EXPECT_TRUE(has(loose, "count(values: Object[], strict?: boolean | null): number;"));
    EXPECT_TRUE(has(loose, "TurboModuleRegistry.getEnforcing<Spec>('NativeTest')"));

    const std::string wrapper = generateTypedWrapperTs(m, "../specs/NativeTest", "../typed/NativeTest", "x");
    EXPECT_TRUE(has(wrapper, "import type {Spec} from '../typed/NativeTest';"));
    EXPECT_TRUE(has(wrapper, "const Test = NativeTest as unknown as Spec;"));

    const std::string base = generateTypedModuleBase(m, "AppSpecsJSI.h", {"conf.bridging.hpp"}, "x");
    EXPECT_TRUE(has(base, "class NativeTestTyped : public NativeTestCxxSpec<NativeTestTyped>"));
    EXPECT_TRUE(has(base, "virtual void start(jsi::Runtime &rt, models::Options options, AsyncCallback<models::Event> onEvent, "
                          "AsyncCallback<> onDone, std::optional<AsyncCallback<std::string>> onUrl) = 0;"));
    EXPECT_TRUE(has(base, "virtual AsyncPromise<models::Options> fetch(jsi::Runtime &rt, std::string id) = 0;"));
    EXPECT_TRUE(has(base, "virtual std::optional<models::Options> current(jsi::Runtime &rt) = 0;"));
    EXPECT_TRUE(has(base, "virtual double count(jsi::Runtime &rt, std::vector<double> values, std::optional<bool> strict) = 0;"));

    const std::string reg = generateModuleRegistration({m});
    EXPECT_TRUE(has(reg, "#include <ReactCommon/CxxTurboModuleUtils.h>"));
    EXPECT_TRUE(has(reg, "#include \"TestModule.h\""));
    EXPECT_TRUE(has(reg, "registerCxxModuleToGlobalModuleMap(std::string(NativeTestTyped::kModuleName),"));
    EXPECT_TRUE(has(reg, "return std::make_shared<TestModule>(std::move(jsInvoker));"));
}

TEST(Modules, RejectsWhatRnSpecsCantCarry)
{
    const ProgramFile f = parseSpec(R"(
        import type {TurboModule} from 'react-native';
        import type {Mixed, Options} from '../models/conf';
        export interface Spec extends TurboModule {
          mixed(value: Mixed): void;
          answer(cb: (x: number) => number): void;
          generic<T>(x: T): void;
          rest(...xs: number[]): void;
          notAMethod: string;
          readonly onMaybe: CodegenTypes.EventEmitter<Options | null>;
          readonly onMixed: CodegenTypes.EventEmitter<Mixed>;
        }
    )");
    EXPECT_TRUE(hasError(f.result, "NativeTest.mixed: parameter 'value'")) << errorsOf(f.result);
    EXPECT_TRUE(hasError(f.result, "can be more than one kind of JS value"));
    EXPECT_TRUE(hasError(f.result, "NativeTest.answer: callback 'cb' must return void"));
    EXPECT_TRUE(hasError(f.result, "NativeTest.generic: generic methods aren't supported"));
    EXPECT_TRUE(hasError(f.result, "NativeTest.rest: rest parameters aren't supported"));
    EXPECT_TRUE(hasError(f.result, "NativeTest.notAMethod: a TurboModule spec may only contain methods and events"));
    EXPECT_TRUE(hasError(f.result, "NativeTest.onMaybe: an event's value can't be null or undefined"));
    EXPECT_TRUE(hasError(f.result, "NativeTest.onMixed: the event's value ('Mixed') can be more than one kind of JS value"));
}

TEST(Modules, SpecFileNameMustStartWithNative)
{
    const ParseResult r = parseModelsChecked(R"(
        import type {TurboModule} from 'react-native';
        export interface Spec extends TurboModule { ping(): string; }
    )");
    EXPECT_TRUE(hasError(r, "must start with 'Native'"));
}

// --- Kotlin / Swift (platform TurboModules) ------------------------------------
// Compiled and run for real: Swift by the SwiftParity test, Kotlin by the RN
// spike's JVM tests, both on fixtures/payloads/cases.json.

namespace
{
    SchemaLookup lookupIn(const std::vector<ModelSchema> &schemas)
    {
        return [&schemas](const std::string &n) -> const ModelSchema *
        { return findModel(schemas, n); };
    }
} // namespace

TEST(Platform, KotlinModels)
{
    const auto s = parseClean(R"(
        export type Status = "on" | "off";
        export type Shape = { kind: "circle"; r: number } | { kind: "square"; side: number };
        interface Box { size: number; status: Status; label?: string; note: string | null; keys: string[] }
    )");
    const std::string kt = generateKotlinModels(s, lookupIn(s), {"com.example"}, "x.ts");
    EXPECT_TRUE(has(kt, "package com.example"));
    EXPECT_TRUE(has(kt, "sealed class Status(val wire: String) {"));
    EXPECT_TRUE(has(kt, "data object On : Status(\"on\")"));
    EXPECT_TRUE(has(kt, "data class Unknown(val raw: String) : Status(raw)")); // OTA-safe fallback
    EXPECT_TRUE(has(kt, "data class Box(\n    val size: Double,\n    val status: Status,\n    val label: String? = null,\n    val note: String?,"));
    EXPECT_TRUE(has(kt, "put(\"size\", this@Box.size)")); // not the buildMap receiver's `size`
    EXPECT_TRUE(has(kt, "sealed interface Shape {"));
    EXPECT_TRUE(has(kt, "data class Circle(val value: com.example.ShapeCircle) : Shape"));
    EXPECT_TRUE(has(kt, "val kind: String get() = \"circle\""));
}

TEST(Platform, SwiftModels)
{
    const auto s = parseClean(R"(
        export type Status = "on" | "off";
        export type Toggle = { enabled: true; level: number } | { enabled: false };
        interface Node { label: string; parent?: Node; children: Node[] }
    )");
    const std::string sw = generateSwiftModels(s, lookupIn(s), {"App"}, "x.ts");
    EXPECT_TRUE(has(sw, "public enum AppStatus: Hashable {"));
    EXPECT_TRUE(has(sw, "case unknown(String)"));
    EXPECT_TRUE(has(sw, "case `true`(AppToggleTrue)")); // keyword case names are escaped
    EXPECT_TRUE(has(sw, "public var parent: AppBox<AppNode>?")); // a struct can't contain itself
    EXPECT_TRUE(has(sw, "public var children: [AppNode]"));
}

TEST(Platform, ModuleAdapters)
{
    const ProgramFile f = parseSpec(R"(
        import type {TurboModule} from 'react-native';
        import type {Options, Event} from '../models/conf';
        export interface Spec extends TurboModule {
          start(options: Options, onEvent: (event: Event) => void): void;
          fetch(id: string): Promise<Options>;
          version(): string;
          /** @passthrough */
          legacy(options: Options, done: () => void): void;
        }
    )");
    ASSERT_TRUE(f.result.errors.empty()) << errorsOf(f.result);
    const auto models = parseModels(R"(
        export type Env = "prod" | "dev";
        export interface Options { id: string; env: Env; retries?: number; }
        export interface Event { at: number; }
    )");
    const ModuleSchema &m = f.result.modules[0];
    const std::string kt = generateKotlinModule(m, lookupIn(models), {"com.example"}, "x");
    EXPECT_TRUE(has(kt, "fun start(options: Options, onEvent: (Event) -> Unit)"));
    EXPECT_TRUE(has(kt, "fun fetch(id: String, promise: TypedPromise<Options>)"));
    EXPECT_TRUE(has(kt, "fun versionTyped(): String")); // same JVM signature as RN's version(): renamed
    EXPECT_TRUE(has(kt, "fun NativeTestTyped.startFromJs(options: ReadableMap?, onEvent: Callback?)"));
    EXPECT_FALSE(has(kt, "fun legacy("));
    const std::string sw = generateSwiftModule(m, lookupIn(models), {""}, "x");
    EXPECT_TRUE(has(sw, "func start(_ options: Options, onEvent: @escaping (Event) -> Void)"));
    EXPECT_TRUE(has(sw, "@objc public func start(_ options: NSDictionary?, onEvent: @escaping ([Any]) -> Void)"));
    EXPECT_FALSE(has(sw, "func legacy("));

    // @passthrough: React Native's own types, declared in the loose spec
    const std::string loose = generateLooseSpecTs(m, lookupIn(models), "x");
    EXPECT_TRUE(has(loose, "export type Env = 'prod' | 'dev';"));
    EXPECT_TRUE(has(loose, "export type Options = {\n  id: string;\n  env: Env;\n  retries?: number;\n};"));
    EXPECT_TRUE(has(loose, "legacy(options: Options, done: () => void): void;"));
    EXPECT_TRUE(has(loose, "start(options: Object, onEvent: (event: Object) => void): void;"));
}

TEST(Platform, PassthroughRejectsWhatRnCantExpress)
{
    const ProgramFile f = parseSpec(R"(
        import type {TurboModule} from 'react-native';
        export interface Spec extends TurboModule {
          /** @passthrough */
          bad(byKey: Record<string, number>, pair: [number, number]): void;
        }
    )");
    EXPECT_TRUE(hasError(f.result, "NativeTest.bad: @passthrough parameter 'byKey' uses Record / index signature")) << errorsOf(f.result);
    EXPECT_TRUE(hasError(f.result, "@passthrough parameter 'pair' uses a tuple"));
}

// Promise<void>, optional methods and events, on every side.
TEST(Modules, PromiseVoidOptionalMethodsAndEvents)
{
    const ProgramFile f = parseSpec(R"(
        import type {CodegenTypes, TurboModule} from 'react-native';
        import type {Options, Event} from '../models/conf';
        export interface Spec extends TurboModule {
          save(options: Options): Promise<void>;
          maybe?(id: string): void;
          maybeOptions?: () => Options;
          maybeFetch?(id: string): Promise<Options>;
          readonly onEvent: CodegenTypes.EventEmitter<Event>;
          readonly onCount: CodegenTypes.EventEmitter<number>;
          readonly onReset: CodegenTypes.EventEmitter<void>;
        }
    )");
    ASSERT_TRUE(f.result.errors.empty()) << errorsOf(f.result);
    const ModuleSchema &m = f.result.modules[0];
    ASSERT_EQ(m.methods.size(), 4u);
    EXPECT_TRUE(m.methods[0].promise);
    EXPECT_FALSE(m.methods[0].returns.has_value()); // Promise<void>
    EXPECT_TRUE(m.methods[1].optional);
    ASSERT_EQ(m.events.size(), 3u);
    EXPECT_FALSE(m.events[2].payload.has_value());

    const auto models = parseModels(R"(
        export type Env = "prod" | "dev";
        export interface Options { id: string; env: Env; retries?: number; }
        export interface Event { at: number; }
    )");
    const std::string loose = generateLooseSpecTs(m, lookupIn(models), "x");
    EXPECT_TRUE(has(loose, "import type {CodegenTypes, TurboModule} from 'react-native';"));
    EXPECT_TRUE(has(loose, "save(options: Object): Promise<void>;"));
    EXPECT_TRUE(has(loose, "maybe?: (id: string) => void;")); // RN reads optional methods in property form
    EXPECT_TRUE(has(loose, "readonly onEvent: CodegenTypes.EventEmitter<Object>;"));
    EXPECT_TRUE(has(loose, "readonly onReset: CodegenTypes.EventEmitter<void>;"));

    const std::string base = generateTypedModuleBase(m, "AppSpecsJSI.h", {}, "x");
    EXPECT_TRUE(has(base, "virtual AsyncPromise<std::nullptr_t> save(jsi::Runtime &rt, models::Options options) = 0;"));
    EXPECT_TRUE(has(base, "virtual void maybe(jsi::Runtime &rt, std::string id)\n        {\n            (void)rt;\n            (void)id;\n        }"));
    EXPECT_TRUE(has(base, "throw jsi::JSError(rt, \"NativeTest.maybeOptions is not implemented\");"));
    EXPECT_TRUE(has(base, "promise.reject(Error(\"NativeTest.maybeFetch is not implemented\"));"));
    EXPECT_TRUE(has(base, "void emitOnEvent(models::Event value)"));
    EXPECT_TRUE(has(base, "NativeTestCxxSpec<NativeTestTyped>::template emitOnEvent<models::Event>(std::move(value));"));
    EXPECT_TRUE(has(base, "using NativeTestCxxSpec<NativeTestTyped>::emitOnReset;"));

    const std::string kt = generateKotlinModule(m, lookupIn(models), {"com.example"}, "x");
    EXPECT_TRUE(has(kt, "fun save(options: Options, promise: TypedPromise<Unit>)"));
    EXPECT_TRUE(has(kt, "TypedPromise(promise) { _: Unit -> null }"));
    EXPECT_TRUE(has(kt, "fun maybeTyped(id: String) {}"));
    EXPECT_TRUE(has(kt, "fun maybeFetch(id: String, promise: TypedPromise<Options>) = promise.reject(\"E_NOT_IMPLEMENTED\""));
    EXPECT_TRUE(has(kt, "fun emitOnEventRaw(value: ReadableMap)\n    fun emitOnEventTyped(value: Event) = emitOnEventRaw("));
    EXPECT_TRUE(has(kt, "fun emitOnCountRaw(value: Double)"));
    EXPECT_FALSE(has(kt, "emitOnResetRaw")); // no value: React Native's emitOnReset() directly

    const std::string sw = generateSwiftModule(m, lookupIn(models), {""}, "x");
    EXPECT_TRUE(has(sw, "func save(_ options: Options, promise: TypedPromise<Void>)"));
    EXPECT_TRUE(has(sw, "@objc public protocol NativeTestEventEmitting: AnyObject {"));
    EXPECT_TRUE(has(sw, "@objc(emitOnEvent:) func emitOnEvent(_ value: NSDictionary)"));
    EXPECT_TRUE(has(sw, "@objc(emitOnCount:) func emitOnCount(_ value: NSNumber)"));
    EXPECT_TRUE(has(sw, "@objc func emitOnReset()"));
    EXPECT_TRUE(has(sw, "public func onEvent(_ value: Event) { emitter?.emitOnEvent("));
    EXPECT_TRUE(has(sw, "var events: NativeTestEvents! { get set }"));
    EXPECT_TRUE(has(sw, "@objc public init(impl: AnyObject, events emitter: NativeTestEventEmitting)"));
    EXPECT_TRUE(has(sw, "func maybe(_ id: String) {\n    }")); // protocol extension default
}
