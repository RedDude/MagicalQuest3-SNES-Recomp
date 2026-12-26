# Portable toolchain for this project (source it): GCC, CMake, Ninja, Python.
MQ3_TC="${MQ3_TC:-/c/Users/$USERNAME/AppData/Local/mq3-toolchain}"
export PATH="$MQ3_TC/gcc/mingw64/bin:$MQ3_TC/py/Scripts:$PATH"
export PYTHON="$MQ3_TC/py/Scripts/python.exe"
