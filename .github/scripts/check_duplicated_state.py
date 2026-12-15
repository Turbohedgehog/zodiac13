#!/usr/bin/env python3
"""Fails on data defined in more than one of the given binaries (executable, plugins).

A library statically linked into several plugins keeps a copy of its globals in each, so
state meant to be process-wide (a logger registry, a cache, a hook) silently splits per
plugin -- as spdlog's registry did. `nm` can't tell a constant from mutable data, so known
harmless duplicates are allowed below, each with its reason; anything else is an error.
"""

import collections
import os
import re
import subprocess
import sys

DATA_SYMBOL_TYPES = set("BbDdu")
COMPILER_EMITTED = re.compile(r"^(typeinfo|vtable|VTT|guard variable|construction vtable) ")

ALLOWED = [
    (r"^flecs::",
     "flecs's C++ headers keep per-binary type caches and entity ids; SyncFlecsOsApi and "
     "name lookup reconcile them (z13_plugin_smoke)"),
    (r"^std::", "standard-library constants (ranges CPOs, in_place tags); libstdc++ is shared"),
    (r"^(__|_DYNAMIC$|_GLOBAL_OFFSET_TABLE_$|DW\.ref\.|completed\.\d+$|_TLS_MODULE_BASE_$|_end$|_edata$)",
     "toolchain bookkeeping in every ELF object (_end and _edata: lld's segment ends)"),
    (r"^rfl::Field<", "reflect-cpp field-name constants"),
    (r"^enchantum::(enum_to_index|to_string)$", "enchantum stateless callable constants"),
    (r"^flatbuffers::(kHashFunctions\d+$|data<|\(anonymous namespace\)::TokenToString\(int\)::tokens$|Parser::)",
     "FlatBuffers constants and parser scratch; each binary parses its own schemas"),
    (r"^flatbuffers::(\(anonymous namespace\)::g_(load_file|file_exists)_function$|ClassicLocale::instance_$|"
     r"PathSeparatorSet$)",
     "FlatBuffers util globals the parser pulls in: nothing sets the file hooks, the rest are constants"),
    (r"^flexbuffers::\w+::Empty\w*\(\)::\w+$", "FlexBuffers empty-value constants"),
    (r"^boost::(system::(detail::\w+_cat_holder<void>::instance$|error_code::location\(\) const::loc$|"
     r"error_category::init_stdcat\(\) const::mx_$)|filesystem::|container::(std_)?piecewise_construct)",
     "Boost.Filesystem/System linked by lib_core and raylib_module: error categories compare "
     "by id, and nothing changes the path locale"),
    (r"^\(anonymous namespace\)::g_(path_locale|path_locale_deleter|dot_path|dot_dot_path)$",
     "Boost.Filesystem path globals, as above"),
    (r"^boost::integral_constant<bool, true>::operator mpl_::bool_<true> const&\(\) const::data$",
     "the static inside Boost.TypeTraits' conversion to an MPL constant, which the R-tree in `rooms` instantiates: "
     "an empty constant per binary"),
    (r"^spdlog::details::os::default_eol$",
     "a header's `static const char* = SPDLOG_EOL`: a constant line ending per binary, which a "
     "Release build inlines and a Debug build keeps as a symbol"),
    (r"^z13::(\w+::|\(anonymous namespace\)::)*k[A-Z]\w*$",
     "constexpr constants from our headers and from the .cpp files of static libraries"),
    (r"^z13::Tags<.*>::kValues$",
     "the tag list of a command's `Tags<...>`: a constexpr table from a header, in each plugin that registers a command with it"),
    (r"^flatbuffers::GetTypeSize\(reflection::BaseType\)::sizes$",
     "FlatBuffers' table of scalar sizes, a constant in a header that the settings library's reflection reads pull into each plugin"),
    (r"^z13::fbs::input::EnumNames\w+\(\)::names$|^z13::fbs::input::EnumValues\w+\(\)::values$",
     "FlatBuffers' enum name and value tables, constants in a header the `input` static library pulls into each plugin"),
    (r"^boost::function_n<.*token_finderF<.*stored_vtable$",
     "Boost.Algorithm's split functor vtables in `input`'s config loader: constants per binary"),
    (r"enum_constant_to_name.*(6result|::result)$",
     "flecs' name of an enum constant, a string it works out once per binary for each enum a component holds"),
    (r"::data\(\)::bfbsData$", "binary FlatBuffers schemas embedded by flatc"),
    (r"::\w+\(\) const::bfbs_string$", "a string field's schema default, which flatc's accessor returns: a constant"),
    (r"::__tracy_source_location\d+U?$",
     "Tracy's constexpr zone locations (Z13_PROFILE) in a static library linked into two plugins; "
     "the profiler itself is the shared TracyClient"),
]


def DataSymbols(binary):
    output = subprocess.run(
        ["nm", "--demangle", "--defined-only", binary], capture_output=True, text=True, check=True).stdout
    for line in output.splitlines():
        parts = line.split(" ", 2)
        if len(parts) == 3 and parts[1] in DATA_SYMBOL_TYPES and not COMPILER_EMITTED.match(parts[2]):
            yield parts[2]


def main(binaries):
    owners = collections.defaultdict(set)
    for binary in binaries:
        for symbol in DataSymbols(binary):
            owners[symbol].add(os.path.basename(binary))

    allowed = [(re.compile(pattern), reason) for pattern, reason in ALLOWED]
    unexpected = sorted(
        (symbol, sorted(where)) for symbol, where in owners.items()
        if len(where) > 1 and not any(pattern.search(symbol) for pattern, _ in allowed))
    for symbol, where in unexpected:
        print(f"::error::{symbol} is defined in {', '.join(where)}")
    if unexpected:
        print(f"{len(unexpected)} data symbols are duplicated across binaries: make the library that "
              "defines them shared (triplets/), or allow them here with a reason if they're constants.")
        return 1
    print(f"no unexpected duplicated data across {len(binaries)} binaries")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
