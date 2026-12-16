# A partial SFML package can define some targets even when SFML_FOUND is false.
# Only expose the installed targets to the client when all three modules are available.
# Импортированные цели из этого подкаталога по умолчанию локальны.
# Делаем их видимыми родителю только при наличии всех трёх модулей.
find_package(SFML 2.6.2 EXACT CONFIG QUIET COMPONENTS graphics window system)
if(SFML_FOUND)
    foreach(module graphics window system)
        set_property(TARGET sfml-${module} PROPERTY IMPORTED_GLOBAL TRUE)
    endforeach()
endif()
