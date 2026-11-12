// ===========================================================================
// Phase F — TurboModule emitter implementation. See module_emitter.hpp.
// ===========================================================================
#include "generator/module_emitter.hpp"

#include <cstddef>

namespace codegen_cli
{
    namespace
    {

        const std::string IND1 = "    ";
        const std::string IND2 = "        ";

        std::string banner(const std::string &comment, const std::string &source)
        {
            return comment + " AUTO-GENERATED from " + source + " by codegen_cli - do not edit by hand.\n";
        }

        std::string looseOf(const TypeRef &t, const SchemaLookup &lookup)
        {
            const std::string loose = looseSpecType(t, lookup);
            return loose.empty() ? "Object" : loose; // rejected by the parser; never emitted for a valid spec
        }

        std::string looseParam(const ParamSchema &p, const SchemaLookup &lookup)
        {
            std::string type;
            if (p.callback)
            {
                type = "(";
                for (std::size_t i = 0; i < p.callbackArgs.size(); ++i)
                    type += (i == 0 ? "" : ", ") + p.callbackArgNames[i] + ": " + looseOf(p.callbackArgs[i], lookup);
                type += ") => void";
            }
            else
                type = looseOf(p.type, lookup);
            // optional *and* nullable, so RN accepts undefined and null alike
            return p.name + (p.optional ? "?: " + (p.callback ? "(" + type + ")" : type) + " | null" : ": " + type);
        }

        std::string cppValue(const TypeRef &t)
        {
            return typeToCpp(t, "models::");
        }

        std::string cppParam(const ParamSchema &p)
        {
            std::string type;
            if (p.callback)
            {
                type = "AsyncCallback<";
                for (std::size_t i = 0; i < p.callbackArgs.size(); ++i)
                    type += (i == 0 ? "" : ", ") + cppValue(p.callbackArgs[i]);
                type += ">";
            }
            else
                type = cppValue(p.type);
            if (p.optional)
                type = "std::optional<" + type + ">";
            return type + " " + cppIdentifier(p.name);
        }

        std::string cppReturn(const MethodSchema &m)
        {
            if (!m.returns)
                return "void";
            if (m.promise)
                return "AsyncPromise<" + cppValue(*m.returns) + ">";
            return cppValue(*m.returns);
        }

    } // namespace

    std::string moduleBaseName(const ModuleSchema &m)
    {
        return m.name.rfind("Native", 0) == 0 && m.name.size() > 6 ? m.name.substr(6) : m.name;
    }

    namespace
    {
        // A `@passthrough` method in React Native's own types (validated by the parser).
        std::string passthroughMethod(const MethodSchema &method, const SchemaLookup &lookup,
                                      std::vector<std::pair<std::string, std::string>> &decls)
        {
            std::string why;
            auto ts = [&](const TypeRef &t)
            { return rnCodegenType(t, lookup, decls, why); };
            std::string out = "  " + method.name + "(";
            for (std::size_t i = 0; i < method.params.size(); ++i)
            {
                const ParamSchema &p = method.params[i];
                std::string t;
                if (p.callback)
                {
                    t = "(";
                    for (std::size_t a = 0; a < p.callbackArgs.size(); ++a)
                        t += (a ? ", " : "") + p.callbackArgNames[a] + ": " + ts(p.callbackArgs[a]);
                    t += ") => void";
                }
                else
                    t = ts(p.type);
                out += (i ? ", " : "") + p.name + (p.optional ? "?: " + (p.callback ? "(" + t + ")" : t) + " | null" : ": " + t);
            }
            out += "): ";
            if (!method.returns)
                out += "void";
            else if (method.promise)
                out += "Promise<" + ts(*method.returns) + ">";
            else
                out += ts(*method.returns);
            return out + ";\n";
        }
    } // namespace

    std::string generateLooseSpecTs(const ModuleSchema &m, const SchemaLookup &lookup, const std::string &source)
    {
        std::vector<std::pair<std::string, std::string>> decls;
        std::string passthrough;
        for (const MethodSchema &method : m.methods)
            if (method.passthrough)
                passthrough += passthroughMethod(method, lookup, decls);
        std::string out = banner("//", source) +
                          "// The loose spec React Native's codegen reads: every value is typed only by\n"
                          "// its JS kind. App code uses the typed module (" +
                          moduleBaseName(m) +
                          ") instead; the C++ side\n"
                          "// receives the real model types through Bridging<T>.\n"
                          "import type {TurboModule} from 'react-native';\n"
                          "import {TurboModuleRegistry} from 'react-native';\n\n";
        if (!decls.empty())
        {
            out += "// Types of the @passthrough methods, in React Native's own terms (its codegen\n"
                   "// doesn't follow imports), so those methods keep their native signatures.\n";
            for (const auto &d : decls)
                out += "export " + d.second + "\n";
            out += "\n";
        }
        out += "export interface Spec extends TurboModule {\n" + passthrough;
        for (const MethodSchema &method : m.methods)
        {
            if (method.passthrough)
                continue;
            out += "  " + method.name + "(";
            for (std::size_t i = 0; i < method.params.size(); ++i)
                out += (i == 0 ? "" : ", ") + looseParam(method.params[i], lookup);
            out += "): ";
            if (!method.returns)
                out += "void";
            else if (method.promise)
                out += "Promise<" + looseOf(*method.returns, lookup) + ">";
            else if (method.returns->kind == TypeRef::Kind::Optional)
                out += looseOf(method.returns->args[0], lookup) + " | null";
            else
                out += looseOf(*method.returns, lookup);
            out += ";\n";
        }
        return out + "}\n\nexport default TurboModuleRegistry.getEnforcing<Spec>('" + m.name + "');\n";
    }

    std::string generateTypedWrapperTs(const ModuleSchema &m, const std::string &nativeSpecImport,
                                       const std::string &typedSpecImport, const std::string &source)
    {
        const std::string name = moduleBaseName(m);
        return banner("//", source) +
               "// The " + m.name + " TurboModule with its real types: the same native object\n"
               "// as the loose spec React Native's codegen reads, seen through the typed Spec.\n"
               "import Native" + name + " from '" + nativeSpecImport + "';\n"
               "import type {Spec} from '" + typedSpecImport + "';\n\n"
               "const " + name + " = Native" + name + " as unknown as Spec;\n\n"
               "export default " + name + ";\n";
    }

    std::string generateTypedModuleBase(const ModuleSchema &m, const std::string &rnSpecHeader,
                                        const std::vector<std::string> &bridgingHeaders, const std::string &source)
    {
        const std::string name = moduleBaseName(m);
        const std::string typed = m.name + "Typed";
        const std::string spec = m.name + "CxxSpec";
        std::string out = "#pragma once\n" + banner("//", source) +
                          "// Typed C++ face of the " + m.name + " TurboModule. Implement it as\n"
                          "//   class " + name + "Module : public facebook::react::" + typed + "\n"
                          "// in \"" + name + "Module.h\" (with a constructor taking the CallInvoker).\n"
                          "// React Native's generated " + spec + " calls these methods and converts\n"
                          "// every argument and result with Bridging<T>; callbacks are AsyncCallback\n"
                          "// (callable from any thread) and promises AsyncPromise.\n"
                          "#include <" + rnSpecHeader + ">\n\n"
                          "#include <memory>\n#include <optional>\n#include <string>\n\n"
                          "#include <react/bridging/Function.h>\n#include <react/bridging/Promise.h>\n\n";
        for (const std::string &h : bridgingHeaders)
            out += "#include \"" + h + "\"\n";
        out += "\nnamespace facebook::react\n{\n\n" + IND1 + "class " + typed + " : public " + spec + "<" + typed + ">\n" +
               IND1 + "{\n" + IND1 + "public:\n" + IND2 + "explicit " + typed +
               "(std::shared_ptr<CallInvoker> jsInvoker) : " + spec + "(std::move(jsInvoker)) {}\n";
        for (const MethodSchema &method : m.methods)
        {
            out += "\n" + IND2 + "virtual " + cppReturn(method) + " " + method.name + "(jsi::Runtime &rt";
            for (const ParamSchema &p : method.params)
                out += ", " + cppParam(p);
            out += ") = 0;\n";
        }
        return out + IND1 + "};\n\n} // namespace facebook::react\n";
    }

    std::string generateModuleProviderMm(const ModuleSchema &m)
    {
        const std::string name = moduleBaseName(m);
        return banner("//", "a TurboModule spec") +
               "// iOS: hands React Native the C++ " + m.name + " module. Registered via\n"
               "// package.json codegenConfig.ios.modulesProvider: { \"" + m.name + "\": \"" + m.name + "Provider\" }.\n"
               "#import <Foundation/Foundation.h>\n#import <ReactCommon/RCTTurboModule.h>\n\n"
               "#import \"" + name + "Module.h\"\n\n"
               "@interface " + m.name + "Provider : NSObject <RCTModuleProvider>\n@end\n\n"
               "@implementation " + m.name + "Provider\n\n"
               "- (std::shared_ptr<facebook::react::TurboModule>)getTurboModule:\n"
               "    (const facebook::react::ObjCTurboModule::InitParams &)params\n{\n"
               "  return std::make_shared<facebook::react::" + name + "Module>(params.jsInvoker);\n}\n\n@end\n";
    }

    std::string generateModuleRegistry(const std::vector<ModuleSchema> &modules)
    {
        std::string out = "#pragma once\n" + banner("//", "the TurboModule specs") +
                          "// Android: call typedNativeModuleProvider from OnLoad.cpp's cxxModuleProvider.\n"
                          "#include <memory>\n#include <string>\n\n#include <ReactCommon/TurboModule.h>\n\n";
        for (const ModuleSchema &m : modules)
            out += "#include \"" + moduleBaseName(m) + "Module.h\"\n";
        out += "\nnamespace facebook::react\n{\n\n" + IND1 +
               "inline std::shared_ptr<TurboModule> typedNativeModuleProvider(const std::string &name,\n" + IND1 +
               "                                                              const std::shared_ptr<CallInvoker> &jsInvoker)\n" +
               IND1 + "{\n";
        for (const ModuleSchema &m : modules)
            out += IND2 + "if (name == " + m.name + "Typed::kModuleName)\n" + IND2 + IND1 + "return std::make_shared<" +
                   moduleBaseName(m) + "Module>(jsInvoker);\n";
        out += IND2 + "(void)jsInvoker;\n" + IND2 + "return nullptr;\n" + IND1 + "}\n\n} // namespace facebook::react\n";
        return out;
    }

} // namespace codegen_cli
