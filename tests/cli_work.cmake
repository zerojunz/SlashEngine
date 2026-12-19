
file(REMOVE_RECURSE "${WORKDIR}")
file(MAKE_DIRECTORY "${WORKDIR}")
set(ENV{SLASH_HOME} "${WORKDIR}/home")
set(project "${WORKDIR}/game")

function(run_cli)
    cmake_parse_arguments(RUN "" "INPUT" "ARGS" ${ARGN})
    set(input)
    if(RUN_INPUT)
        set(input INPUT_FILE "${RUN_INPUT}")
    endif()
    execute_process(
        COMMAND "${CLI}" ${RUN_ARGS}
        ${input}
        OUTPUT_VARIABLE out
        ERROR_VARIABLE err
        RESULT_VARIABLE status
        WORKING_DIRECTORY "${WORKDIR}")
    set(status "${status}" PARENT_SCOPE)
    set(out "${out}" PARENT_SCOPE)
    set(err "${err}" PARENT_SCOPE)
endfunction()

function(expect_status wanted what)
    if(NOT status EQUAL wanted)
        message(FATAL_ERROR "${what} exited with ${status}, not ${wanted}\n--- stdout ---\n${out}\n"
                            "--- stderr ---\n${err}")
    endif()
endfunction()

function(expect_contains text haystack what)
    string(FIND "${haystack}" "${text}" position)
    if(position EQUAL -1)
        message(FATAL_ERROR "${what} lacks \"${text}\"\n--- stdout ---\n${out}\n--- stderr ---\n${err}")
    endif()
endfunction()

run_cli(ARGS init "${project}")
expect_status(0 "init")

file(WRITE "${WORKDIR}/session.jsonl"
"{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"entity.create\",\"params\":{\"id\":\"crate\",\"components\":{\"Transform2D\":{\"position\":[111,0]}}}}
{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"scene.save\",\"params\":{\"path\":\"level.scene.json\"}}
{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"component.set\",\"params\":{\"id\":\"crate\",\"components\":{\"Transform2D\":{\"position\":[777,0]}}}}
{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"scene.save\",\"params\":{\"path\":\"level.scene.json\"}}
")
run_cli(ARGS rpc --project "${project}" INPUT "${WORKDIR}/session.jsonl")
expect_status(0 "the agent's session")
file(READ "${project}/level.scene.json" level)
expect_contains("777" "${level}" "the level the agent saved")

run_cli(ARGS work checkpoints --json --project "${project}")
expect_status(0 "work checkpoints")
expect_contains("\"n\":2" "${out}" "work checkpoints")

function(history_files result)
    file(GLOB_RECURSE found RELATIVE "${project}/.slash" "${project}/.slash/history/logs/*"
         "${project}/.slash/history-state/*")
    list(SORT found)
    set(${result} "${found}" PARENT_SCOPE)
endfunction()
history_files(files_before)
run_cli(ARGS work restore 9 --project "${project}")
expect_status(1 "work restore of a checkpoint that isn't there")
expect_contains("has no checkpoint 9" "${err}" "work restore 9")
run_cli(ARGS work restore 1 --session nope --project "${project}")
expect_status(1 "work restore of a session that isn't there")
history_files(files_after)
if(NOT "${files_before}" STREQUAL "${files_after}")
    message(FATAL_ERROR "a restore that failed its checks left files in the history:\n"
                        "before: ${files_before}\nafter: ${files_after}")
endif()

run_cli(ARGS work restore 1 --project "${project}")
expect_status(0 "work restore 1")
expect_contains("\"restored\":1" "${out}" "work restore 1")
file(READ "${project}/level.scene.json" level)
expect_contains("111" "${level}" "the restored level")
string(FIND "${level}" "777" moved)
if(NOT moved EQUAL -1)
    message(FATAL_ERROR "the restored level still has x 777:\n${level}")
endif()

run_cli(ARGS work video --out work.ivf --project "${project}")
expect_status(0 "work video")
if(NOT EXISTS "${project}/work.ivf")
    message(FATAL_ERROR "work video wrote no video\n${out}\n${err}")
endif()
if(EXISTS "${project}/.slash/work/video")
    message(FATAL_ERROR "work video left ${project}/.slash/work/video behind")
endif()

run_cli(ARGS work video --out "${project}/.slash" --project "${project}")
expect_status(1 "work video into a folder")
if(EXISTS "${project}/.slash/work/video")
    message(FATAL_ERROR "a failed work video left ${project}/.slash/work/video behind")
endif()

file(READ "${project}/project.json" settings)
string(REGEX REPLACE "^{" "{\"history\": {\"mode\": \"off\"}," settings "${settings}")
file(WRITE "${project}/project.json" "${settings}")
file(READ "${project}/level.scene.json" before)
run_cli(ARGS work restore 2 --project "${project}")
expect_status(1 "work restore with history off")
expect_contains("project history is off; checkpoints are kept in it" "${err}"
                "work restore with history off")
file(READ "${project}/level.scene.json" after)
if(NOT before STREQUAL after)
    message(FATAL_ERROR "work restore with history off changed the level")
endif()
run_cli(ARGS work video --out again.ivf --project "${project}")
expect_status(1 "work video with history off")
expect_contains("project history is off; checkpoints are kept in it" "${err}"
                "work video with history off")
if(EXISTS "${project}/.slash/work/video")
    message(FATAL_ERROR "work video left ${project}/.slash/work/video behind")
endif()
