# The project's GitHub repository ("owner/repo"). Single source: cmake/repository.json
# (CMake, scripts/*.ps1 and tools/public_sync.py read the same file). Fork: change the file
# or pass -DSONA_UPDATE_REPO=<owner/repo>.
include_guard(GLOBAL)
function(sona_default_repository out)
    file(READ ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/repository.json _json)
    string(JSON _repo GET "${_json}" repository)
    set(${out} "${_repo}" PARENT_SCOPE)
endfunction()
