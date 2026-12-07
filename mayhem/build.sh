#!/usr/bin/env bash
#
# mayhem/build.sh — build rviz's config + property layer, its mesh loader and the Path display,
# four libFuzzer harnesses, their standalone reproducers, and upstream's own config_test / property_test /
# uniform_string_stream_test gtests.
#
# rviz is a ROS 1 package. Debian trixie (the base image) packages the ROS 1 libraries it needs
# (roscpp, rosconsole, resource_retriever, tf2, common_msgs, ...), but not python_qt_binding, which
# upstream's catkin CMakeLists requires (only for src/python_bindings), so catkin can't configure.
# The upstream sources under test are compiled directly here instead (no upstream file is modified):
# the .rviz config reader/writer (src/rviz/config.cpp, yaml_config_*.cpp), the typed property tree
# (src/rviz/properties/*), the mesh loader (src/rviz/mesh_loader.cpp, against apt's
# resource_retriever, assimp and Ogre 1.12) and the Path display (src/rviz/default_plugin/
# path_display.cpp with display.cpp, frame_manager.cpp and the ogre_helpers it draws with).
set -euo pipefail
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH
: "${SANITIZER_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer}"
: "${DEBUG_FLAGS:=-g -gdwarf-3}"
: "${CC:=clang}" ; : "${CXX:=clang++}" ; : "${LIB_FUZZING_ENGINE:=-fsanitize=fuzzer}"
: "${MAYHEM_JOBS:=$(nproc)}"
: "${COVERAGE_FLAGS=}"
: "${SRC:=/mayhem}"
export SANITIZER_FLAGS DEBUG_FLAGS CC CXX LIB_FUZZING_ENGINE MAYHEM_JOBS COVERAGE_FLAGS
cd "$SRC"

MOC=$(command -v moc 2>/dev/null || echo /usr/lib/qt5/bin/moc)
[ -x "$MOC" ] || MOC=/usr/lib/qt5/bin/moc
PKGS="Qt5Core Qt5Gui Qt5Widgets OGRE yaml-cpp"
QT_CFLAGS=$(pkg-config --cflags $PKGS)
QT_LIBS="$(pkg-config --libs $PKGS)"
INC="-I$SRC/mayhem/stub_include -I$SRC/src -I$SRC/src/test"

R=src/rviz
P=src/rviz/properties
LIB_SRCS="$R/config.cpp $R/yaml_config_reader.cpp $R/yaml_config_writer.cpp $R/uniform_string_stream.cpp
  $P/property.cpp $P/property_tree_model.cpp $P/float_edit.cpp $P/bool_property.cpp $P/int_property.cpp
  $P/float_property.cpp $P/string_property.cpp $P/enum_property.cpp $P/editable_enum_property.cpp
  $P/combo_box.cpp $P/editable_combo_box.cpp $P/vector_property.cpp $P/quaternion_property.cpp
  $P/color_property.cpp $P/color_editor.cpp $P/parse_color.cpp $P/line_edit_with_button.cpp"

# Build directories live under build/ (gitignored upstream), so `git clean -ffdX` removes them.
GEN=build/mayhem-moc
mkdir -p "$GEN"
MOC_SRCS=""
for s in $LIB_SRCS src/test/mock_property_change_receiver.cpp; do
  h="${s%.cpp}.h"
  if [ -f "$h" ] && grep -q Q_OBJECT "$h"; then
    m="$GEN/moc_$(basename "${h%.h}").cpp"
    "$MOC" $INC "$h" -o "$m.tmp" && mv "$m.tmp" "$m"
    MOC_SRCS="$MOC_SRCS $m"
  fi
done
LIB_MOC=$(echo $MOC_SRCS | tr ' ' '\n' | grep -v mock_property_change_receiver || true)
MOCK_MOC="$GEN/moc_mock_property_change_receiver.cpp"

# compile <outdir> <flags> <sources...> -> prints object paths
compile() {
  local out="$1" flags="$2"; shift 2
  mkdir -p "$out"
  local objs="" pids=() s o
  for s in "$@"; do
    o="$out/$(echo "$s" | tr '/' '_' ).o"
    $CXX -std=c++17 -fPIC $flags $INC $QT_CFLAGS -c "$s" -o "$o" &
    pids+=($!)
    objs="$objs $o"
    if [ "${#pids[@]}" -ge "$MAYHEM_JOBS" ]; then wait "${pids[0]}"; pids=("${pids[@]:1}"); fi
  done
  for p in "${pids[@]}"; do wait "$p"; done
  echo $objs
}

# 1) Sanitized + DWARF-3 project objects, the harnesses and their standalone reproducers.
FZ=build/mayhem-fuzz
FFLAGS="-O1 $SANITIZER_FLAGS $DEBUG_FLAGS -fsanitize=fuzzer-no-link"
LIB_OBJS=$(compile "$FZ/lib" "$FFLAGS" $LIB_SRCS $LIB_MOC)
$CXX $SANITIZER_FLAGS $DEBUG_FLAGS -c mayhem/lsan_off.cc -o "$FZ/lsan_off.o"
$CC $SANITIZER_FLAGS $DEBUG_FLAGS -c "$STANDALONE_FUZZ_MAIN" -o "$FZ/standalone_main.o"
for h in yaml_config property_load; do
  HOBJ=$(compile "$FZ/h" "$FFLAGS" mayhem/fuzz_$h.cpp)
  $CXX $SANITIZER_FLAGS $DEBUG_FLAGS $LIB_FUZZING_ENGINE $HOBJ $LIB_OBJS "$FZ/lsan_off.o" $QT_LIBS \
    -o "$SRC/fuzz_$h"
  $CXX $SANITIZER_FLAGS $DEBUG_FLAGS $HOBJ $LIB_OBJS "$FZ/lsan_off.o" "$FZ/standalone_main.o" $QT_LIBS \
    -o "$SRC/fuzz_$h-standalone"
done

# 1b) The mesh loader (STL/COLLADA/OBJ/... through resource_retriever + assimp into an Ogre mesh and
#     its materials).
ML_LIBS="$(pkg-config --libs OGRE) -lassimp -lresource_retriever -lrosconsole -lroscpp_serialization -lrostime -lboost_filesystem -ltinyxml2"
# UBSan's nonnull-attribute and pointer-overflow checks are relaxed on this one file (ASan and every
# other UBSan check stay on and halting): an empty mesh file makes resource_retriever return a null
# buffer, and as soon as assimp reads it, ResourceIOStream::Read computes null + n
# (mesh_loader.cpp:83) and calls memcpy(buf, NULL, 0) (mesh_loader.cpp:88). That is UB but
# harmless, and would halt every run within the first inputs.
ML_OBJ=$(compile "$FZ/ml" "$FFLAGS -fno-sanitize=nonnull-attribute,pointer-overflow" $R/mesh_loader.cpp)
HOBJ=$(compile "$FZ/h" "$FFLAGS" mayhem/fuzz_mesh_loader.cpp)
$CXX $SANITIZER_FLAGS $DEBUG_FLAGS $LIB_FUZZING_ENGINE $HOBJ $ML_OBJ "$FZ/lsan_off.o" $ML_LIBS \
  -o "$SRC/fuzz_mesh_loader"
$CXX $SANITIZER_FLAGS $DEBUG_FLAGS $HOBJ $ML_OBJ "$FZ/lsan_off.o" "$FZ/standalone_main.o" $ML_LIBS \
  -o "$SRC/fuzz_mesh_loader-standalone"

# 1c) The Path display (default_plugin/path_display.cpp) with the Display / FrameManager machinery it
#     runs in, against apt's roscpp, tf2_ros, message_filters and nav_msgs. pluginlib and class_loader
#     are the ROS 2 builds Debian ships; they are only needed for the PLUGINLIB_EXPORT_CLASS macro.
ROS_INC="-I/usr/include/pluginlib -I/usr/include/class_loader -I/usr/include/rcpputils -I/usr/include/rcutils"
PD_SRCS="$R/display.cpp $R/frame_manager.cpp $R/panel_dock_widget.cpp $R/load_resource.cpp
  $R/default_plugin/path_display.cpp $P/status_property.cpp $P/status_list.cpp $P/ros_topic_property.cpp
  $R/ogre_helpers/billboard_line.cpp $R/ogre_helpers/arrow.cpp $R/ogre_helpers/axes.cpp
  $R/ogre_helpers/shape.cpp $R/ogre_helpers/object.cpp $R/ogre_helpers/apply_visibility_bits.cpp"
PD_MOC=""
for h in $(for s in $PD_SRCS; do echo "${s%.cpp}.h"; done) $R/display_context.h $R/message_filter_display.h; do
  if [ -f "$h" ] && grep -q Q_OBJECT "$h"; then
    m="$GEN/moc_$(basename "${h%.h}").cpp"
    "$MOC" $INC "$h" -o "$m.tmp" && mv "$m.tmp" "$m"
    PD_MOC="$PD_MOC $m"
  fi
done
PD_LIBS="$QT_LIBS -lroscpp -lrosconsole -lroscpp_serialization -lrostime -ltf2_ros -ltf2 -lmessage_filters
  -lroslib -lrospack -lclass_loader -lrcpputils -lrcutils -lconsole_bridge -lboost_system -lboost_thread
  -lboost_filesystem"
PD_OBJS=$(compile "$FZ/pd" "$FFLAGS $ROS_INC" $PD_SRCS $PD_MOC)
HOBJ=$(compile "$FZ/h" "$FFLAGS $ROS_INC" mayhem/fuzz_path_display.cpp)
$CXX $SANITIZER_FLAGS $DEBUG_FLAGS $LIB_FUZZING_ENGINE $HOBJ $PD_OBJS $LIB_OBJS "$FZ/lsan_off.o" $PD_LIBS \
  -o "$SRC/fuzz_path_display"
$CXX $SANITIZER_FLAGS $DEBUG_FLAGS $HOBJ $PD_OBJS $LIB_OBJS "$FZ/lsan_off.o" "$FZ/standalone_main.o" $PD_LIBS \
  -o "$SRC/fuzz_path_display-standalone"

# 2) Upstream's own gtests (src/test/CMakeLists.txt: config_test, property_test,
#    uniform_string_stream_test), NORMAL flags.
TS=build/mayhem-test
TFLAGS="-O1 $COVERAGE_FLAGS"
T_LIB=$(compile "$TS/lib" "$TFLAGS" $LIB_SRCS $LIB_MOC)
T_CFG=$(compile "$TS/cfg" "$TFLAGS" src/test/config_test.cpp)
T_PROP=$(compile "$TS/prop" "$TFLAGS" src/test/property_test.cpp src/test/mock_property_change_receiver.cpp "$MOCK_MOC")
T_USS=$(compile "$TS/uss" "$TFLAGS" src/test/uniform_string_stream_test.cpp)
$CXX $COVERAGE_FLAGS $T_CFG $T_LIB -lgtest $QT_LIBS -pthread -o "$TS/config_test"
$CXX $COVERAGE_FLAGS $T_PROP $T_LIB -lgtest $QT_LIBS -pthread -o "$TS/property_test"
$CXX $COVERAGE_FLAGS $T_USS $T_LIB -lgtest $QT_LIBS -pthread -o "$TS/uniform_string_stream_test"
echo "build.sh: done"
