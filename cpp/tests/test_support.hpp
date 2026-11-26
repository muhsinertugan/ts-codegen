#pragma once
// ===========================================================================
// Helpers shared by the generator tests (test_parser.cpp, test_emitters.cpp,
// test_modules.cpp): read a model, find a schema or field, check errors.
// ===========================================================================
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>
#include "generator/bridging_emitter.hpp"
#include "generator/emitter.hpp"
#include "generator/module_emitter.hpp"
#include "generator/parser.hpp"
#include "generator/platform_emitters.hpp"
#include "generator/source_stamp.hpp"
#include "generator/type_utils.hpp"

namespace fs = std::filesystem;

#ifndef TS_CODEGEN_REPO_ROOT
#define TS_CODEGEN_REPO_ROOT "."
#endif

namespace test_support
{
    using namespace ts_codegen;


    inline const fs::path kRoot = TS_CODEGEN_REPO_ROOT;

    inline std::string slurp(const fs::path &p)
    {
        std::ifstream in(p, std::ios::binary);
        std::ostringstream ss;
        ss << in.rdbuf();
        return ss.str();
    }

    inline std::string readModel(const std::string &file)
    {
        return slurp(kRoot / "ts" / "src" / "models" / file);
    }

    inline const ModelSchema *findModel(const std::vector<ModelSchema> &v, const std::string &name)
    {
        for (const ModelSchema &m : v)
            if (m.name == name)
                return &m;
        return nullptr;
    }

    inline const FieldSchema *findField(const ModelSchema &m, const std::string &name)
    {
        for (const FieldSchema &f : m.fields)
            if (f.name == name)
                return &f;
        return nullptr;
    }

    // C++ type of `model.field`, or a marker naming what's missing.
    inline std::string cppOf(const std::vector<ModelSchema> &schemas, const std::string &model, const std::string &field)
    {
        const ModelSchema *m = findModel(schemas, model);
        if (m == nullptr)
            return "<no model " + model + ">";
        const FieldSchema *f = findField(*m, field);
        if (f == nullptr)
            return "<no field " + field + ">";
        return fieldToCpp(*f);
    }

    inline std::vector<std::string> memberWires(const ModelSchema &e)
    {
        std::vector<std::string> out;
        for (const FieldSchema &m : e.fields)
            out.push_back(m.cppName + "=" + m.wireValue);
        return out;
    }

    inline bool hasError(const ParseResult &r, const std::string &needle)
    {
        for (const std::string &e : r.errors)
            if (e.find(needle) != std::string::npos)
                return true;
        return false;
    }

    inline std::string errorsOf(const ParseResult &r)
    {
        std::string out;
        for (const std::string &e : r.errors)
            out += "\n  " + e;
        return out;
    }

    // Parses `source` and fails the test on any diagnostic.
    inline std::vector<ModelSchema> parseClean(const std::string &source)
    {
        const ParseResult r = parseModelsChecked(source);
        EXPECT_TRUE(r.errors.empty()) << errorsOf(r);
        return r.schemas;
    }

    inline bool has(const std::string &out, const std::string &needle)
    {
        return out.find(needle) != std::string::npos;
    }

} // namespace test_support
