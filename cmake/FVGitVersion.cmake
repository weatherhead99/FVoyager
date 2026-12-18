# The version from git tags, computed as setuptools_scm does for the Python
# package (python/pyproject.toml: version_scheme "post-release", local
# scheme "node-and-date"), so the viewer and the client report the same:
#
#   on a tag vX.Y.Z (or X.Y.Z)    X.Y.Z
#   N commits after it            X.Y.Z.postN+g<hash>
#   uncommitted changes           X.Y.Z.postN+g<hash>.dYYYYMMDD (post0 on the tag)
#   no tag yet                    0.0.postN+g<hash>   (N: all commits)
#
# Without a git checkout (a `git archive` tarball) the describe line of
# .git_archival.txt, which git fills in (export-subst in .gitattributes), is
# used the same way; failing that, 0.0.0. -DFV_VERSION=... overrides it all
# (e.g. for distribution packages).
#
#   fv_version_from_git(<source dir>)
#
# sets, in the caller's scope:
#   FV_VERSION          the full string above
#   FV_VERSION_NUMERIC  the tag as MAJOR.MINOR.PATCH, for project(VERSION)
# and makes CMake reconfigure when HEAD, the branch or the tags move. It
# needs no project() (call it before, to pass the number to project()).

function(fv_version_from_git source_dir)
  set(full "")
  set(tag "")

  if(DEFINED FV_VERSION AND NOT FV_VERSION STREQUAL "")
    set(full "${FV_VERSION}")
    string(REGEX MATCH "^[vV]?([0-9]+(\\.[0-9]+)*)" _ "${full}")
    set(tag "${CMAKE_MATCH_1}")
  else()
    find_program(FV_GIT_EXECUTABLE NAMES git)
    mark_as_advanced(FV_GIT_EXECUTABLE)
    set(describe "")
    set(count "")
    set(node "")
    set(dirty FALSE)
    set(not_git 1)
    if(FV_GIT_EXECUTABLE)
      execute_process(COMMAND "${FV_GIT_EXECUTABLE}" rev-parse --show-toplevel --git-dir
                      WORKING_DIRECTORY "${source_dir}" RESULT_VARIABLE failed
                      OUTPUT_VARIABLE out OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
      if(NOT failed)
        string(REPLACE "\n" ";" out "${out}")
        list(GET out 0 top)
        list(GET out 1 git_dir)
        # Only our own checkout: not some repository an archive was unpacked in.
        file(REAL_PATH "${top}" top)
        file(REAL_PATH "${source_dir}" here)
        if(top STREQUAL here)
          set(not_git 0)
        endif()
      endif()
    endif()

    if(NOT not_git)
      # The same command setuptools_scm runs.
      execute_process(COMMAND "${FV_GIT_EXECUTABLE}" describe --dirty --tags --long --match "*[0-9]*"
                      WORKING_DIRECTORY "${source_dir}" RESULT_VARIABLE no_tag
                      OUTPUT_VARIABLE describe OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
      if(no_tag)
        set(describe "")
        execute_process(COMMAND "${FV_GIT_EXECUTABLE}" rev-parse --short HEAD
                        WORKING_DIRECTORY "${source_dir}" OUTPUT_VARIABLE node
                        OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        execute_process(COMMAND "${FV_GIT_EXECUTABLE}" rev-list --count HEAD
                        WORKING_DIRECTORY "${source_dir}" OUTPUT_VARIABLE count
                        OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        execute_process(COMMAND "${FV_GIT_EXECUTABLE}" status --porcelain --untracked-files=no
                        WORKING_DIRECTORY "${source_dir}" OUTPUT_VARIABLE changes
                        OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(NOT changes STREQUAL "")
          set(dirty TRUE)
        endif()
      endif()
      _fv_version_watch_git("${source_dir}" "${git_dir}")
    elseif(EXISTS "${source_dir}/.git_archival.txt")
      file(STRINGS "${source_dir}/.git_archival.txt" lines)
      foreach(line IN LISTS lines)
        if(line MATCHES "^describe-name: *(.+)$")
          set(value "${CMAKE_MATCH_1}")
          if(NOT value MATCHES "Format:")   # not filled in: not from git archive
            set(describe "${value}")
          endif()
        endif()
      endforeach()
      if(NOT CMAKE_SCRIPT_MODE_FILE)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source_dir}/.git_archival.txt")
      endif()
    endif()

    if(describe MATCHES "^(.+)-([0-9]+)-g([0-9a-f]+)(-dirty)?$")
      set(tag "${CMAKE_MATCH_1}")
      set(count "${CMAKE_MATCH_2}")
      set(node "${CMAKE_MATCH_3}")
      if(CMAKE_MATCH_4)
        set(dirty TRUE)
      endif()
    elseif(NOT describe STREQUAL "")
      set(tag "${describe}")   # an archive made at a tag: just its name
      set(count 0)
    endif()

    # The version in the tag, e.g. fvoyager-v1.2.0 -> 1.2.0.
    if(tag MATCHES "([0-9]+(\\.[0-9]+)*)[^/]*$")
      string(REGEX MATCH "[0-9]+(\\.[0-9]+)*" tag "${CMAKE_MATCH_0}")
    elseif(node STREQUAL "")
      set(tag "")
    else()
      set(tag "0.0")   # no tag yet
    endif()

    if(tag STREQUAL "")
      set(full "0.0.0")
      set(tag "0.0.0")
      message(STATUS "FVoyager version: no git tags or archive information; using 0.0.0")
    elseif(count STREQUAL "0" AND NOT dirty)
      set(full "${tag}")
    else()
      if(count STREQUAL "")
        set(count 0)
      endif()
      set(full "${tag}.post${count}+g${node}")
      if(dirty)
        string(TIMESTAMP today "%Y%m%d" UTC)
        string(APPEND full ".d${today}")
      endif()
    endif()
  endif()

  # project(VERSION) wants numbers: MAJOR.MINOR.PATCH.
  string(REPLACE "." ";" parts "${tag}")
  list(LENGTH parts n)
  while(n LESS 3)
    list(APPEND parts 0)
    math(EXPR n "${n} + 1")
  endwhile()
  list(SUBLIST parts 0 3 parts)
  list(JOIN parts "." numeric)

  set(FV_VERSION "${full}" PARENT_SCOPE)
  set(FV_VERSION_NUMERIC "${numeric}" PARENT_SCOPE)
endfunction()

# Reconfigure when a commit, checkout or tag changes what describe says.
function(_fv_version_watch_git source_dir git_dir)
  if(NOT IS_ABSOLUTE "${git_dir}")
    set(git_dir "${source_dir}/${git_dir}")
  endif()
  execute_process(COMMAND "${FV_GIT_EXECUTABLE}" rev-parse --git-common-dir
                  WORKING_DIRECTORY "${source_dir}" OUTPUT_VARIABLE common_dir
                  OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  if(common_dir STREQUAL "")
    set(common_dir "${git_dir}")
  elseif(NOT IS_ABSOLUTE "${common_dir}")
    set(common_dir "${source_dir}/${common_dir}")
  endif()
  execute_process(COMMAND "${FV_GIT_EXECUTABLE}" symbolic-ref -q HEAD
                  WORKING_DIRECTORY "${source_dir}" OUTPUT_VARIABLE branch
                  OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  set(watched "${git_dir}/HEAD" "${common_dir}/packed-refs" "${common_dir}/refs/tags")
  if(NOT branch STREQUAL "")
    list(APPEND watched "${common_dir}/${branch}")
  endif()
  foreach(path IN LISTS watched)
    if(EXISTS "${path}" AND NOT CMAKE_SCRIPT_MODE_FILE)
      set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
    endif()
  endforeach()
endfunction()
