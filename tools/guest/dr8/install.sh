exec >/boot/BuildBB.log 2>&1
set -ex
cd /boot/tmp
mwcc -RTTI -enum int -ansi off -o bridge.o -c /boot/develop/projects/Cirrus/cirrus.cpp
mwld -o BBBridge bridge.o
setfile BBBridge
mwcc -RTTI -enum int -ansi off -o card.o -c /boot/develop/projects/s3/s3.cpp
mwld -o bbvideo card.o -G -nodefaults -export pragma /boot/develop/libraries/scalls.o
setfile bbvideo
mv BBBridge /boot/bin/BBBridge
dir=/boot/system/add-ons/app_server
mv "$dir/cirrus" cirrus
mv bbvideo "$dir/bbvideo"
mv cirrus "$dir/cirrus"
echo >>/boot/system/UserBootscript
echo '/boot/bin/BBBridge >/boot/tmp/bridge.log 2>&1 &' >>/boot/system/UserBootscript
echo DR8_BUILD_OK
