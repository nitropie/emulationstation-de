#!/bin/sh
#  SPDX-License-Identifier: MIT
#
#  ES-DE Frontend
#  Emscripten_dependencies_setup.sh
#
#  Downloads and prepares the external dependencies for building in-tree.
#  If the directories already exist they will be removed and the source code will be downloaded again.
#
#  This script needs to run from the root of the ES-DE repository.
#  It's only intended to be used on Linux systems.
#

# Goto equivalent.
##### if false; then
##### fi # if false; then

if [ ! -f .clang-format ]; then
  echo "You need to run this script from the root of the repository."
  exit
fi

echo "Setting up Emscripten dependencies in the ./external directory..."

cd external

echo
echo "Setting up libiconv"
rm -rf libiconv*
curl -LO https://ftp.gnu.org/pub/gnu/libiconv/libiconv-1.18.tar.gz
tar xvzf libiconv-1.18.tar.gz

if [ ! -d libiconv-1.18 ]; then
  echo "libiconv directory is missing, aborting."
  exit
fi

mv libiconv-1.18 libiconv
rm libiconv-1.18.tar.gz

echo
echo "Setting up gettext"
rm -rf gettext*
curl -LO https://ftp.gnu.org/pub/gnu/gettext/gettext-0.24.tar.gz
tar xvzf gettext-0.24.tar.gz

if [ ! -d gettext-0.24 ]; then
  echo "gettext directory is missing, aborting."
  exit
fi

mv gettext-0.24 gettext
rm gettext-0.24.tar.gz

cd gettext
echo
echo Patching getlocalename_l-unsafe.c files
sed -i 's/ #error \"Please port gnulib getlocalename_l-unsafe.c.*/\/\/Patched out/' gettext-tools/gnulib-lib/getlocalename_l-unsafe.c
sed -i 's/ #error \"Please port gnulib getlocalename_l-unsafe.c.*/\/\/Patched out/' gettext-runtime/gnulib-lib/getlocalename_l-unsafe.c
sed -i 's/ #error \"Please port gnulib getlocalename_l-unsafe.c.*/\/\/Patched out/' gettext-runtime/intl/gnulib-lib/getlocalename_l-unsafe.c

cd ..

echo
echo "Setting up ICU"
rm -rf icu
rm -rf icu_native
git clone -n --filter=tree:0 https://github.com/unicode-org/icu.git
cd icu
git sparse-checkout set --no-cone icu4c
git checkout release-77-1
cd ..
cp -rp icu icu_native
cp ../es-app/assets/icu_filters.json icu/icu4c/source/

echo
# Download each codec into a new directory and verify the exact release archive.
fetch_codec() {
  name=$1
  url=$2
  checksum=$3
  download_dir=$(mktemp -d "${TMPDIR:-/tmp}/es-de-codec.XXXXXX") || return 1
  if ! curl -fL "$url" -o "$download_dir/source.tar.gz" ||
     ! echo "$checksum  $download_dir/source.tar.gz" | sha256sum -c -; then
    rm -rf "$download_dir"
    return 1
  fi
  rm -rf "$name"
  mkdir "$name" || return 1
  if ! tar -xzf "$download_dir/source.tar.gz" -C "$name" --strip-components=1; then
    rm -rf "$download_dir"
    return 1
  fi
  rm -rf "$download_dir"
}

echo "Setting up zlib"
fetch_codec zlib https://zlib.net/zlib-1.4.tar.gz 02dd159783677a749c04adbdd02b55b8a2bcc7e054f51b76b549199a916ad584 || exit 1
mkdir zlib/build

echo "Setting up libpng"
fetch_codec libpng https://download.sourceforge.net/libpng/libpng-1.6.59.tar.gz 86a3e4b501f7f50e392c4e456ea158893e9a595b1c63eb88c7bb9f6cf8772dad || exit 1

echo "Setting up libjpeg-turbo"
fetch_codec libjpeg-turbo https://github.com/libjpeg-turbo/libjpeg-turbo/releases/download/3.1.4.1/libjpeg-turbo-3.1.4.1.tar.gz ecae8008e2cc9ade2f2c1bb9d5e6d4fb73e7c433866a056bd82980741571a022 || exit 1

echo "Setting up libwebp"
fetch_codec libwebp https://storage.googleapis.com/downloads.webmproject.org/releases/webp/libwebp-1.6.0.tar.gz e4ab7009bf0629fd11982d4c2aa83964cf244cffba7347ecd39019a9e38c4564 || exit 1

echo
echo "Setting up LibTIFF"
rm -rf libtiff
git clone https://gitlab.com/libtiff/libtiff.git

if [ ! -d libtiff ]; then
  echo "libtiff directory is missing, aborting."
  exit
fi

cd libtiff
git checkout v4.7.0
cd ..

echo
echo "Setting up OpenJPEG"
rm -rf openjpeg
git clone https://github.com/uclouvain/openjpeg.git

if [ ! -d openjpeg ]; then
  echo "openjpeg directory is missing, aborting."
  exit
fi

cd openjpeg
git checkout v2.5.0
mkdir build
cd ..

echo
echo "Setting up HarfBuzz"
rm -rf harfbuzz
git clone https://github.com/harfbuzz/harfbuzz.git

if [ ! -d harfbuzz ]; then
  echo "harfbuzz directory is missing, aborting."
  exit
fi

cd harfbuzz
git checkout 11.0.1
mkdir build
cd ..

echo
echo "Setting up FreeType"
rm -rf freetype
git clone https://github.com/freetype/freetype.git

if [ ! -d freetype ]; then
  echo "FreeType directory is missing, aborting."
  exit
fi

cd freetype
git checkout VER-2-13-3
mkdir build
cd ..

echo
echo "Setting up Fontconfig"
rm -rf fontconfig
git clone https://gitlab.freedesktop.org/fontconfig/fontconfig.git

if [ ! -d fontconfig ]; then
  echo "fontconfig directory is missing, aborting."
  exit
fi

cd fontconfig
git checkout 2.14.2
cd ..

echo
echo "Setting up Poppler"
rm -rf poppler
git clone https://gitlab.freedesktop.org/poppler/poppler.git

if [ ! -d poppler ]; then
  echo "poppler directory is missing, aborting."
  exit
fi

cd poppler
git checkout poppler-24.08.0
mkdir build
cd ..

echo
echo "Setting up SDL"
rm -rf SDL
git clone https://github.com/libsdl-org/SDL.git

if [ ! -d SDL ]; then
  echo "SDL directory is missing, aborting."
  exit
fi

cd SDL
git checkout release-2.32.2
ln -s include SDL2
mkdir build
cd ..

echo
echo "Setting up OpenSSL"
rm -rf openssl
git clone https://github.com/openssl/openssl.git

if [ ! -d openssl ]; then
  echo "OpenSSL directory is missing, aborting."
  exit
fi

cd openssl
git checkout openssl-3.4.1
cd ..

echo
echo "Setting up curl"
rm -rf curl
git clone https://github.com/curl/curl.git

if [ ! -d curl ]; then
  echo "curl directory is missing, aborting."
  exit
fi

cd curl
git checkout curl-8_13_0
cd ..

echo
echo "Setting up libgit2"
rm -rf libgit2
git clone https://github.com/libgit2/libgit2.git

if [ ! -d libgit2 ]; then
  echo "libgit2 directory is missing, aborting."
  exit
fi

cd libgit2
git checkout v1.9.0
mkdir build
find .. -name 'CMakeLists.txt' -exec sed -i 's|C_STANDARD 90|C_STANDARD 99|' {} \;
cd ..

echo
echo "Setting up pugixml"
rm -rf pugixml
git clone https://github.com/zeux/pugixml.git

if [ ! -d pugixml ]; then
  echo "pugixml directory is missing, aborting."
  exit
fi

cd pugixml
git checkout v1.15
cd ..

echo
echo "Setting up FFmpeg"
rm -rf ffmpeg.wasm
git clone https://github.com/ffmpegwasm/ffmpeg.wasm.git

if [ ! -d ffmpeg.wasm ]; then
  echo "ffmpeg.wasm directory is missing, aborting."
  exit
fi

cd ffmpeg.wasm
git checkout v12.15
