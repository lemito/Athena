SUBSCRIBER(lemito)

RUN_PROGRAM(
    cmake
    -B build
    -DCMAKE_BUILD_TYPE=Release
    -DPython3_EXECUTABLE=/usr/bin/python3.12
    -S .
    OUT_DIR build
)