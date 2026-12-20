bitmap is for icons, it's colorless and headless; splash and modal isn't 
using bitmap  

## Bitmap helper folder
The folder `bitmap_tools` contains scripts to convert icons in png format to 
the PortaPack readable format in `bitmap.hpp`.  

## Updating shared icons

Replace the corresponding source in `firmware/graphics` when redesigning a
shared icon. Use its existing `bitmap_*` name in every view, including the
settings preview. The generated C++17 inline definitions let the linker
keep one copy across translation units.

From the repository root, regenerate the header and check it with Python
and Pillow. The ELF check also requires the ARM toolchain on PATH.

```sh
(cd firmware/application && python ../tools/bitmap_tools/make_bitmap.py ../graphics)
python firmware/tools/bitmap_tools/check_shared_bitmaps.py
python firmware/tools/bitmap_tools/check_shared_bitmaps.py --elf build/firmware/application/application.elf
```

The source check compares the generated header and rejects identical
monochrome icons under different names. The optional ELF check also
reports duplicate linked symbols and total bitmap storage.

### Convert a folder contains one or more icon.png to one bitmap.hpp
The `make_bitmap.py` is the traditional helper, well tested. The folder with 
the icons is given as argument and generates the `./bitmap.hpp`. This file 
needs to be copied to `mayhem-firmware/firmware/application/`.  
The icon size needs to be a multiple of 8. The generated icon is black/white.  

### Convert bitmap array to icon.png
The `bitmap_arr_reverse_decode.py` takes an array from the bitmap.hpp and 
convert it back to a png.  

### Convert both ways
The `pp_png2hpp.py` is based on the privious scripts, as all in one solution.  
With the `--hpp bitmap.hpp` file and the `--graphics /folder_to/png_icons/` 
arguments, theis script will generate a `bitmap.hpp`.  
Add the `--reverse` argument to generate png icons from the given `bitmap.hpp`.  

Especially the reverse function got a parser, to automatic get the filename 
and size of the image.
