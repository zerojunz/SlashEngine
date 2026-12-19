#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace slash::command {

struct CppField {
    std::string declaration;
    std::string doc;
    std::string access;
    int line = 0;
};

struct CppSymbol {
    std::string kind;
    std::string name;
    std::string scope;
    std::string member_of;
    std::string access;
    std::string signature;
    std::string doc;
    int line = 0;
    bool definition = false;
    std::vector<std::string> body_identifiers;
    std::vector<CppField> fields;
};

struct CppDefine {
    std::string name;
    std::string params;
    std::string doc;
    int line = 0;
};

struct CppMacro {
    std::string name;
    std::vector<std::string> args;
    int line = 0;
};

struct CppString {
    std::string value;
    std::string callee;
    std::size_t arg = 0;
    std::vector<std::string> args;
    std::string function;
    std::string compared;
    int line = 0;
};

struct CppOutline {
    std::vector<CppSymbol> symbols;
    std::vector<CppDefine> defines;
    std::vector<CppMacro> macros;
    std::vector<CppString> strings;
    std::vector<std::string> includes;
    std::vector<std::string> identifiers;
    int lines = 0;
};

[[nodiscard]] CppOutline outline_cpp(std::string_view text);

}
