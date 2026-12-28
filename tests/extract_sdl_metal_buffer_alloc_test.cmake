cmake_minimum_required(VERSION 3.25)

if(NOT DEFINED SDL3_SOURCE_DIR OR NOT DEFINED OUT_DIR)
    message(FATAL_ERROR "SDL3_SOURCE_DIR and OUT_DIR are required")
endif()

function(extract_between out_var text start_anchor end_anchor label)
    string(FIND "${text}" "${start_anchor}" start_pos)
    if(start_pos EQUAL -1)
        message(FATAL_ERROR "Missing start anchor for ${label}: ${start_anchor}")
    endif()
    math(EXPR after_start "${start_pos} + 1")
    string(SUBSTRING "${text}" ${after_start} -1 after_start_text)
    string(FIND "${after_start_text}" "${start_anchor}" second_start)
    if(NOT second_start EQUAL -1)
        message(FATAL_ERROR "Duplicate start anchor for ${label}: ${start_anchor}")
    endif()
    string(FIND "${after_start_text}" "${end_anchor}" rel_end_pos)
    if(rel_end_pos EQUAL -1)
        message(FATAL_ERROR "Missing end anchor for ${label}: ${end_anchor}")
    endif()
    math(EXPR length "${rel_end_pos} + 1")
    string(SUBSTRING "${text}" ${start_pos} ${length} slice)
    set(${out_var} "${slice}" PARENT_SCOPE)
endfunction()

function(replace_exact_count var_name original patched expected_count)
    set(working "${${var_name}}")
    set(count 0)
    set(out "")
    string(LENGTH "${original}" orig_len)
    while(TRUE)
        string(FIND "${working}" "${original}" at)
        if(at EQUAL -1)
            break()
        endif()
        string(SUBSTRING "${working}" 0 ${at} prefix)
        string(APPEND out "${prefix}${patched}")
        math(EXPR rest_at "${at} + ${orig_len}")
        string(SUBSTRING "${working}" ${rest_at} -1 working)
        math(EXPR count "${count} + 1")
    endwhile()
    if(NOT count EQUAL expected_count)
        message(FATAL_ERROR "Expected ${expected_count} matches for '${original}', found ${count}")
    endif()
    string(APPEND out "${working}")
    set(${var_name} "${out}" PARENT_SCOPE)
endfunction()

file(MAKE_DIRECTORY "${OUT_DIR}")

file(READ "${SDL3_SOURCE_DIR}/src/gpu/metal/SDL_gpu_metal.m" metal_text)
extract_between(align_slice "${metal_text}"
    "static inline Uint32 METAL_INTERNAL_NextHighestAlignment("
    "// Quit"
    "METAL_INTERNAL_NextHighestAlignment")
extract_between(destroy_slice "${metal_text}"
    "static void METAL_INTERNAL_DestroyBufferContainer("
    "static void METAL_ReleaseBuffer("
    "METAL_INTERNAL_DestroyBufferContainer")
extract_between(create_slice "${metal_text}"
    "static MetalBuffer *METAL_INTERNAL_CreateBuffer("
    "// This function assumes that it's called from within an autorelease pool\nstatic MetalUniformBuffer *METAL_INTERNAL_CreateUniformBuffer("
    "METAL_INTERNAL_CreateBuffer..METAL_CreateTransferBuffer")
extract_between(prepare_slice "${metal_text}"
    "static MetalBuffer *METAL_INTERNAL_PrepareBufferForWrite("
    "// TransferBuffer Data"
    "METAL_INTERNAL_PrepareBufferForWrite")

extract_between(map_slice "${metal_text}"
    "static void *METAL_MapTransferBuffer("
    "static void METAL_UnmapTransferBuffer("
    "METAL_MapTransferBuffer")
set(objc_slice "${align_slice}\n${destroy_slice}\n${create_slice}\n${prepare_slice}\n${map_slice}\n")
file(WRITE "${OUT_DIR}/sdl_metal_buffer_alloc_objc_slice.inc" "${objc_slice}")

set(c_slice "${objc_slice}")
replace_exact_count(c_slice "@autoreleasepool {" "{" 3)
replace_exact_count(c_slice "[buffer->handle contents]" "(void *)buffer->handle" 1)
replace_exact_count(c_slice "id<MTLBuffer>" "MockMTLBuffer *" 1)
replace_exact_count(c_slice
    "[renderer->device newBufferWithLength:size options:resourceOptions]"
    "mock_device_new_buffer(renderer->device, size, resourceOptions)"
    1)
replace_exact_count(c_slice
    "metalBuffer->handle.label = @(debugName);"
    "mock_buffer_set_label(metalBuffer->handle, debugName);"
    1)
replace_exact_count(c_slice
    "container->buffers[i]->handle = nil;"
    "mock_buffer_release(&container->buffers[i]->handle);"
    1)
replace_exact_count(c_slice
    "bufferHandle = nil;"
    "mock_buffer_release(&bufferHandle);"
    1)
replace_exact_count(c_slice
    "newBuffer->handle = nil;"
    "mock_buffer_release(&newBuffer->handle);"
    3)

file(WRITE "${OUT_DIR}/sdl_metal_buffer_alloc_slice.inc" "${c_slice}")
