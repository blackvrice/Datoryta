# 테스트 작업 폴더를 비우고 다시 만든다: cmake -DDIR=<dir> -P prepare_dir.cmake
file(REMOVE_RECURSE "${DIR}")
file(MAKE_DIRECTORY "${DIR}")
