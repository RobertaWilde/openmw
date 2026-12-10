#!/usr/bin/env bash
# Standalone verification for the legacy save field migration (UID 80364).
#
# The full OpenMW CMake build needs OSG/Boost/Qt/etc.; this script compiles the
# registered gtest together with the minimal ESM3 source closure using the
# gtest installed under /home/dev/local and tiny OSG math headers (the ESM
# reader headers only reference osg vector/quaternion value types).
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
WORK="$(mktemp -d /tmp/savefield-migration-XXXXXX)"
STUB="$WORK/osgstub/osg"
mkdir -p "$STUB"

cat > "$STUB/Vec3f" <<'H'
#pragma once
#include <tuple>
namespace osg { struct Vec3f { float mx,my,mz; Vec3f():mx(0),my(0),mz(0){} Vec3f(float a,float b,float c):mx(a),my(b),mz(c){} float x() const { return mx; } float y() const { return my; } float z() const { return mz; } bool operator<(const Vec3f& o) const { return std::tie(mx,my,mz)<std::tie(o.mx,o.my,o.mz); } bool operator==(const Vec3f& o) const { return mx==o.mx&&my==o.my&&mz==o.mz; } }; }
H
cat > "$STUB/Vec2f" <<'H'
#pragma once
namespace osg { struct Vec2f { float x,y; Vec2f():x(0),y(0){} Vec2f(float a,float b):x(a),y(b){} }; }
H
cat > "$STUB/Vec4" <<'H'
#pragma once
namespace osg { struct Vec4f { float x,y,z,w; Vec4f():x(0),y(0),z(0),w(0){} Vec4f(float a,float b,float c,float d):x(a),y(b),z(c),w(d){} Vec4f operator-(const Vec4f& o) const { return Vec4f(x-o.x,y-o.y,z-o.z,w-o.w); } Vec4f operator+(const Vec4f& o) const { return Vec4f(x+o.x,y+o.y,z+o.z,w+o.w); } }; using Vec4 = Vec4f; }
H
cat > "$STUB/Quat" <<'H'
#pragma once
namespace osg { struct Quat { double x,y,z,w; Quat():x(0),y(0),z(0),w(1){} Quat(double a,double b,double c,double d):x(a),y(b),z(c),w(d){} }; }
H

GTEST_INC="/home/dev/local/include"
GTEST_LIB="/home/dev/local/lib/libgtest.a"
GTEST_MAIN="/home/dev/local/lib/libgtest_main.a"
[ -f "$GTEST_INC/gtest/gtest.h" ] || { echo "missing gtest at $GTEST_INC"; exit 2; }

SOURCES=(
  apps/components_tests/esm3/testsavefieldmigration.cpp
  components/esm3/savefieldmigration.cpp
  components/esm3/statstate.cpp
  components/esm3/esmreader.cpp
  components/esm3/esmwriter.cpp
  components/esm3/loadtes3.cpp
  components/esm3/readerscache.cpp
  components/esm/refid.cpp
  components/esm/stringrefid.cpp
  components/esm/generatedrefid.cpp
  components/esm/indexrefid.cpp
  components/esm/formid.cpp
  components/esm/esm3exteriorcellrefid.cpp
  components/esm3/cellid.cpp
  components/toutf8/toutf8.cpp
  components/files/conversion.cpp
  components/files/openfile.cpp
  components/debug/debuglog.cpp
)

cd "$ROOT"
g++ -std=c++20 -O2 -Wall -Wextra -Wno-unused-parameter \
  -I. -I"$WORK/osgstub" -I"$GTEST_INC" \
  "${SOURCES[@]}" "$GTEST_LIB" "$GTEST_MAIN" -lpthread \
  -o "$WORK/test_savefieldmigration"
"$WORK/test_savefieldmigration" "$@"
echo "VERIFY_OK $WORK"
