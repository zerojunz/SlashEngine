
set(file src/tint/lang/core/ir/transform/multiplanar_external_texture.cc)
file(READ ${file} text)
if(text MATCHES "overloaded\\(Ts\\.\\.\\.\\) ->")
    return()
endif()
set(struct "struct overloaded : Ts\\.\\.\\. {(\r?\n)    using Ts::operator\\(\\)\\.\\.\\.;\r?\n};\r?\n")
if(NOT text MATCHES "${struct}")
    message(FATAL_ERROR "${file} no longer defines overloaded as the patch expects")
endif()
string(REGEX REPLACE "(${struct})"
    "\\1template <class... Ts>\\2overloaded(Ts...) -> overloaded<Ts...>;\\2" text "${text}")
file(WRITE ${file} "${text}")
