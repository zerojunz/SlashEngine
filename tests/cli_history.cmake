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
expect_contains("${CLI_OUT}" "\"label\":\"first\"" "history log --snapshots")
expect_contains("${CLI_OUT}" "before restoring first" "history log --snapshots")

# A terminal's restore is the CLI's entry, not an agent's.
run_cli(0 history log --limit 1)
expect_contains("${CLI_OUT}" "\"client\":\"slash-cli\"" "history log --limit 1")
expect_contains("${CLI_OUT}" "\"label\":\"history.restore\"" "history log --limit 1")

# history show takes a change's ID, which the log gives (a snapshot's ID is not one).
string(REGEX MATCH "\"id\":\"([0-9a-f]+)\"" matched "${CLI_OUT}")
if(NOT matched)
    message(FATAL_ERROR "history log printed no change:\n${CLI_OUT}")
endif()
set(change_id ${CMAKE_MATCH_1})
run_cli(0 history show ${change_id} --paths)

# history log pages with --before: the change before the newest is not the newest.
run_cli(0 history log --before ${change_id})
if(CLI_OUT MATCHES "\"id\":\"${change_id}")
    message(FATAL_ERROR "history log --before listed the change it pages from:\n${CLI_OUT}")
endif()

# --dry-run changes nothing and keeps no snapshot.
file(WRITE ${WORKDIR}/notes.txt "three")
run_cli(0 history log --snapshots)
string(REGEX MATCHALL "\"label\":" before_labels "${CLI_OUT}")
list(LENGTH before_labels before_count)
run_cli(0 history restore first --dry-run)
expect_contains("${CLI_OUT}" "\"dry_run\":true" "history restore --dry-run")
file(READ ${WORKDIR}/notes.txt untouched)
if(NOT untouched STREQUAL "three")
    message(FATAL_ERROR "history restore --dry-run changed notes.txt to \"${untouched}\"")
endif()
run_cli(0 history log --snapshots)
string(REGEX MATCHALL "\"label\":" after_labels "${CLI_OUT}")
list(LENGTH after_labels after_count)
if(NOT after_count EQUAL before_count)
    message(FATAL_ERROR "history restore --dry-run kept a snapshot:\n${CLI_OUT}")
endif()

# A usage error is exit 2 and writes nothing to the store.
file(GLOB_RECURSE store_before LIST_DIRECTORIES false ${WORKDIR}/.slash/*)
run_cli(2 history frobnicate)
run_cli(2 history resolve)
run_cli(2 history log --limit abc)
run_cli(2 history show)
run_cli(2 history snapshot)
run_cli(2 history restore)
# run_cli loses an empty argument through ARGN, so call it directly: a quoted "" stays.
execute_process(COMMAND ${CLI} history snapshot ""
    WORKING_DIRECTORY ${WORKDIR}
    RESULT_VARIABLE code
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
if(NOT code EQUAL 2)
    message(FATAL_ERROR "history snapshot \"\" exited ${code}, expected 2\nstdout: ${out}\nstderr: ${err}")
endif()
expect_contains("${err}" "not empty" "history snapshot with an empty label")
# history.restore names snapshots by labels of at most 200 characters.
string(REPEAT "x" 201 long_label)
run_cli(2 history snapshot ${long_label})
expect_contains("${CLI_ERR}" "at most 200 characters" "history snapshot with a long label")
file(GLOB_RECURSE store_after LIST_DIRECTORIES false ${WORKDIR}/.slash/*)
if(NOT "${store_before}" STREQUAL "${store_after}")
    message(FATAL_ERROR "a usage error wrote to the store:\nbefore: ${store_before}\nafter: ${store_after}")
endif()

# History off (a folder with no project.json): the error is on stdout and the exit is 1.
set(EMPTY ${WORKDIR}/empty)
file(MAKE_DIRECTORY ${EMPTY})
run_cli(1 history snapshot x --project ${EMPTY})
expect_contains("${CLI_OUT}" "project history is off" "history snapshot with history off")
file(GLOB empty_files ${EMPTY}/*)
if(NOT "${empty_files}" STREQUAL "")
    message(FATAL_ERROR "history off wrote ${empty_files}")
endif()
