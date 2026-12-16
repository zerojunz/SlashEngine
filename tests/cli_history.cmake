# slash-cli history: snapshot a project's files, change one, restore it, and read the log.
# Run with -DCLI=<slash-cli> -DWORKDIR=<scratch folder>.

function(run_cli expected_exit)
    execute_process(COMMAND ${CLI} ${ARGN}
        WORKING_DIRECTORY ${WORKDIR}
        RESULT_VARIABLE code
        OUTPUT_VARIABLE out
        ERROR_VARIABLE err)
    if(NOT code EQUAL expected_exit)
        message(FATAL_ERROR "slash-cli ${ARGN} exited ${code}, expected ${expected_exit}\nstdout: ${out}\nstderr: ${err}")
    endif()
    set(CLI_OUT "${out}" PARENT_SCOPE)
    set(CLI_ERR "${err}" PARENT_SCOPE)
endfunction()

function(expect_contains text needle what)
    string(FIND "${text}" "${needle}" at)
    if(at EQUAL -1)
        message(FATAL_ERROR "${what} lacks ${needle}:\n${text}")
    endif()
endfunction()

file(REMOVE_RECURSE ${WORKDIR})
file(MAKE_DIRECTORY ${WORKDIR})
run_cli(0 init .)

file(WRITE ${WORKDIR}/notes.txt "one")
run_cli(0 history snapshot first)
expect_contains("${CLI_OUT}" "\"label\":\"first\"" "history snapshot's output")
string(REGEX MATCH "\"id\":\"([0-9a-f]+)\"" matched "${CLI_OUT}")
if(NOT matched)
    message(FATAL_ERROR "history snapshot printed no id:\n${CLI_OUT}")
endif()

file(WRITE ${WORKDIR}/notes.txt "two")
run_cli(0 history restore first)
file(READ ${WORKDIR}/notes.txt restored)
if(NOT restored STREQUAL "one")
    message(FATAL_ERROR "history restore left notes.txt as \"${restored}\", expected \"one\"\n${CLI_OUT}")
endif()

run_cli(0 history log --snapshots)
expect_contains("${CLI_OUT}" "first" "history log --snapshots")
expect_contains("${CLI_OUT}" "before restoring first" "history log --snapshots")

# history show takes a change's ID, which the log gives (a snapshot's ID is not one).
run_cli(0 history log --limit 1)
string(REGEX MATCH "\"id\":\"([0-9a-f]+)\"" matched "${CLI_OUT}")
if(NOT matched)
    message(FATAL_ERROR "history log printed no change:\n${CLI_OUT}")
endif()
run_cli(0 history show ${CMAKE_MATCH_1} --paths)

# Only the four subcommands exist here.
run_cli(2 history frobnicate)
run_cli(2 history resolve)
