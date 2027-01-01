# clang-tidy plugin with the iLoader rule checks. Dev tooling only: it is built against LLVM
# (which uses the STL), so the project's Tier A rules don't apply to it. It is still clang-formatted.

find_package(Clang REQUIRED CONFIG)

add_library(iloader-tidy MODULE iloader_tidy.cpp)
target_include_directories(iloader-tidy SYSTEM PRIVATE ${LLVM_INCLUDE_DIRS} ${CLANG_INCLUDE_DIRS})
# LLVM is built without RTTI; subclassing its types with RTTI on would need typeinfo it doesn't export.
target_compile_options(iloader-tidy PRIVATE -fno-rtti)
# clang-tidy exports its own symbols for plugins, so only the shared LLVM/clang libraries are linked.
target_link_libraries(iloader-tidy PRIVATE clang-cpp LLVM)
