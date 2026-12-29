cmake_minimum_required(VERSION 3.14)
project(koma_cui C)

add_subdirectory(CUI)
add_executable(koma_cui main.c)
target_link_libraries(koma_cui PRIVATE cui::cui)
cui_app_target(koma_cui)
# Link MinGW runtime statically so the exe runs without DLLs
target_link_options(koma_cui PRIVATE -static)
