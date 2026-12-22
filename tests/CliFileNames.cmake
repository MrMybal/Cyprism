# Cooks, validates and dumps files whose folder and names are not ASCII. Windows gives the arguments of a
# program in the code page of the machine; the library takes UTF-8 names.
# cmake -DCLI=<cyprisme_cli> -DWORK=<folder> -P CliFileNames.cmake
cmake_minimum_required(VERSION 3.24)
set(folder "${WORK}/modèles_日本")
file(REMOVE_RECURSE "${folder}")
file(MAKE_DIRECTORY "${folder}")
file(WRITE "${folder}/été.gltf" [=[{"asset":{"version":"2.0"},"nodes":[{"mesh":0}],
"meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],
"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}],
"bufferViews":[{"buffer":0,"byteLength":36}],
"buffers":[{"byteLength":36,"uri":"data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA"}]}]=])

function(run)
    execute_process(COMMAND "${CLI}" ${ARGN} RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "cyprisme_cli ${ARGN}: ${result}\n${output}")
    endif()
endfunction()
run(cook "${folder}/été.gltf" "${folder}/forêt.cyprisme")
run(validate "${folder}/forêt.cyprisme")
run(inspect "${folder}/forêt.cyprisme")
run(dump-debug "${folder}/forêt.cyprisme" "${folder}/forêt.obj")
run(dump-debug "${folder}/forêt.cyprisme" "${folder}/forêt.glb")
# Under these names, not under their bytes read in another code page.
foreach(name IN ITEMS "forêt.cyprisme" "forêt.obj" "forêt.glb")
    if(NOT EXISTS "${folder}/${name}")
        message(FATAL_ERROR "${name} was not written")
    endif()
endforeach()
file(REMOVE_RECURSE "${folder}")
