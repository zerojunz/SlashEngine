# Checks one sample game in a copy of its folder; see CMakeLists.txt.
#
#   cmake -DSAMPLE=<folder> -DWORKDIR=<dir> -DCLI=<slash-cli> -P run_sample.cmake

function(run what)
    execute_process(
        COMMAND ${ARGN}
        WORKING_DIRECTORY "${WORKDIR}"
        OUTPUT_VARIABLE output
        ERROR_VARIABLE errors
        RESULT_VARIABLE result)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "${what} exited with ${result}\n--- stdout ---\n${output}\n"
                            "--- stderr ---\n${errors}")
    endif()
    message(STATUS "${what}: ${output}")
endfunction()

file(REMOVE_RECURSE "${WORKDIR}")
file(COPY "${SAMPLE}/" DESTINATION "${WORKDIR}" PATTERN ".slash" EXCLUDE)
run("slash-cli project validate" "${CLI}" project validate .)
run("slash-cli build" "${CLI}" build --project .)
run("slash-cli test" "${CLI}" test --project .)
file(READ "${WORKDIR}/project.json" project)
string(JSON scene GET "${project}" main_scene)
run("slash-cli run" "${CLI}" run --headless --ticks 600 --scene "${scene}" --project .)
