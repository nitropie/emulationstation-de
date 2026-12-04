#!/bin/sh
#  SPDX-License-Identifier: MIT
#
#  ES-DE Frontend
#  macOS_dependencies_setup.sh
#
#  Downloads and prepares the external dependencies for building in-tree.
#  If the directories already exist they will be removed and the source code will be downloaded again.
#
#  This script needs to run from the root of the repository.
#

if [ ! -f .clang-format ]; then
  echo "You need to run this script from the root of the repository."
  exit
fi

echo "Setting up dependencies in the ./external directory..."

cd external
rm -rf local_install
mkdir local_install

echo
echo "Setting up libiconv"
rm -rf libiconv*
curl -LO https://ftp.gnu.org/pub/gnu/libiconv/libiconv-1.19.tar.gz
tar xvzf libiconv-1.19.tar.gz

if [ ! -d libiconv-1.19 ]; then
  echo "libiconv directory is missing, aborting."
  exit
fi

mv libiconv-1.19 libiconv
rm libiconv-1.19.tar.gz

echo
echo "Setting up gettext"
rm -rf gettext*
curl -LO https://ftp.gnu.org/pub/gnu/gettext/gettext-1.0.tar.gz
tar xvzf gettext-1.0.tar.gz

if [ ! -d gettext-1.0 ]; then
  echo "gettext directory is missing, aborting."
  exit
fi

mv gettext-1.0 gettext
rm gettext-1.0.tar.gz

echo
echo "Setting up ICU"
rm -rf icu
git clone -n --filter=tree:0 https://github.com/unicode-org/icu.git
cd icu
git sparse-checkout set --no-cone icu4c
git checkout release-78.3
cp ../../es-app/assets/icu_filters.json icu4c/source/
cd ..

echo
echo "Setting up libpng"
rm -rf libpng libpng-1.6.59.tar.gz
curl -fL -o libpng-1.6.59.tar.gz https://download.sourceforge.net/libpng/libpng-1.6.59.tar.gz || exit 1
echo "86a3e4b501f7f50e392c4e456ea158893e9a595b1c63eb88c7bb9f6cf8772dad  libpng-1.6.59.tar.gz" | shasum -a 256 -c || exit 1
mkdir libpng
tar -xzf libpng-1.6.59.tar.gz -C libpng --strip-components=1 || exit 1
rm libpng-1.6.59.tar.gz

echo
echo "Setting up HarfBuzz"
rm -rf harfbuzz
git clone https://github.com/harfbuzz/harfbuzz.git

if [ ! -d harfbuzz ]; then
  echo "harfbuzz directory is missing, aborting."
  exit
fi

cd harfbuzz
git checkout 14.2.1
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
git checkout VER-2-14-3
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
git checkout 2.16.1
cd ..

echo
echo "Setting up zstd"
rm -rf zstd
git clone https://github.com/facebook/zstd.git

if [ ! -d zstd]; then
  echo "zstd directory is missing, aborting."
  exit
fi

cd zstd
git checkout v1.5.7
cd ..

echo
echo "Setting up libjpeg-turbo"
rm -rf libjpeg-turbo libjpeg-turbo-3.1.4.1.tar.gz
curl -fL -o libjpeg-turbo-3.1.4.1.tar.gz https://github.com/libjpeg-turbo/libjpeg-turbo/releases/download/3.1.4.1/libjpeg-turbo-3.1.4.1.tar.gz || exit 1
echo "ecae8008e2cc9ade2f2c1bb9d5e6d4fb73e7c433866a056bd82980741571a022  libjpeg-turbo-3.1.4.1.tar.gz" | shasum -a 256 -c || exit 1
mkdir libjpeg-turbo
tar -xzf libjpeg-turbo-3.1.4.1.tar.gz -C libjpeg-turbo --strip-components=1 || exit 1
rm libjpeg-turbo-3.1.4.1.tar.gz
mkdir libjpeg-turbo/build

echo
echo "Setting up LibTIFF"
rm -rf libtiff
git clone https://gitlab.com/libtiff/libtiff.git

if [ ! -d libtiff ]; then
  echo "libtiff directory is missing, aborting."
  exit
fi

cd libtiff
git checkout v4.7.1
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
git checkout v2.5.4
mkdir build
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
git checkout poppler-26.06.0
mkdir build
cd ..

echo
echo "Setting up libwebp"
rm -rf libwebp libwebp-1.6.0.tar.gz
curl -fL -o libwebp-1.6.0.tar.gz https://storage.googleapis.com/downloads.webmproject.org/releases/webp/libwebp-1.6.0.tar.gz || exit 1
echo "e4ab7009bf0629fd11982d4c2aa83964cf244cffba7347ecd39019a9e38c4564  libwebp-1.6.0.tar.gz" | shasum -a 256 -c || exit 1
mkdir libwebp
tar -xzf libwebp-1.6.0.tar.gz -C libwebp --strip-components=1 || exit 1
rm libwebp-1.6.0.tar.gz

echo
echo "Setting up libgit2"
rm -rf libgit2
git clone https://github.com/libgit2/libgit2.git

if [ ! -d libgit2 ]; then
  echo "libgit2 directory is missing, aborting."
  exit
fi

cd libgit2
git checkout v1.9.4
mkdir build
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
echo "Setting up SDL"
rm -rf SDL
git clone https://github.com/libsdl-org/SDL.git

if [ ! -d SDL ]; then
  echo "SDL directory is missing, aborting."
  exit
fi

cd SDL
git checkout release-2.32.10
ln -s include SDL2
mkdir build
cd ..

echo
echo "Setting up Ogg"
rm -rf ogg
git clone https://github.com/xiph/ogg.git

if [ ! -d ogg ]; then
  echo "Ogg directory is missing, aborting."
  exit
fi

cd ogg
git checkout v1.3.6
cd ..

echo
echo "Setting up dav1d"
rm -rf dav1d
git clone https://code.videolan.org/videolan/dav1d.git

if [ ! -d dav1d ]; then
  echo "dav1d directory is missing, aborting."
  exit
fi

cd dav1d
git checkout 1.5.3
cd ..

echo
echo "Setting up FFmpeg"
rm -rf FFmpeg
git clone https://github.com/FFmpeg/FFmpeg.git

if [ ! -d FFmpeg ]; then
  echo "FFmpeg directory is missing, aborting."
  exit
fi

cd FFmpeg
git checkout n8.1.1

echo
echo "Done setting up all dependencies."
