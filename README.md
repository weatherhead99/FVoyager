<p align="center"><img src="data/icons/fvoyager-logo.svg" alt="FVoyager" width="480"></p>

## Intro

FVoyager is a viewer for scientific detector images: FITS, HDF5 and live data from Python and Jupyter.

It is intended to be a modern replacement for many of the uses that instrument and detector engineers would use the
venerable SAOImage ds9 program for. Replacement for "in anger" astronomical uses is not a primary target but would also
be nice.

The main image viewing UI is modelled off the excellent
[pyqtgraph](https://pyqtgraph.readthedocs.io/en/latest/getting_started/images.html) image viewer widget, though written
entirely in c++.

So far the focus is mainly on FITS files because our primary use is in astronomical instruments, though HDF5 files,
numpy arrays and others will follow.

This tool is almost entirely AI coded. I have tried to carefully curate the AI's design and to some extent the
implementation, though I'm sure it wouldn't pass full rigorous review. This is intended mainly to be an image viewer
that works exactly how I've wanted it to for the last 15 years, including starting this project several times and not
having time to write it myself. That said, usage and suggestions by anyone else who wants to look at it is very welcome.

I spent a long time using other image viewers and all had missing points for me. Before trying to use this (very
unstable and lightly tested, vibe coded) viewer program you should consider if one of those fits your needs better. They
are all more widely used, supported, and possibly tailored to your domain better than this one. In no particular order:

- [ds9](https://sites.google.com/cfa.harvard.edu/saoimageds9/home?pli=1&authuser=0) the classic and widely used
  astronomical image viewer with a bajillion useful features. Lacks several modern conveniences, and some specific
  detector engineering features. Really only opens raster graphics and FITS files

- [ginga](https://ginga.readthedocs.io/en/stable/) extremely good modern astronomical image viewer.

- [argos](https://github.com/titusjan/argos) very useful image viewer for HDF5 and similar files, with many similarities
  to this project

- [pyqtgraph](https://www.pyqtgraph.org/) python library for drawing plots and images, rather than a separate
  application. In my opinion, has the absolute best most useful image viewer widget for the type of work I do, and
  FVoyager's main viewer widget is modelled on its interface.

- [firefly](https://github.com/Caltech-IPAC/firefly) very powerful and useful. Takes a bit of setup, and rather
  astronomy focused for what I wanted. Also I'm biased against web stuff for some reason
  
- [openseadragon](https://openseadragon.github.io/) very cool javascript image viewer library for large, multi-scale
  images. Tony Johnson's excellent viewer for the LSST camera was built on this.

## Particular features motivating FVoyager

- Modern, fast rendering (though not YET GPU accelerated), convenient image view, with optional right click drag to zoom
  (like pyqtgraph), and a nice live histogram view at the right, which shows also a stretched histogram with the correct
  colour scaling you will actually see in the image (these features implemented thanks to the excellent
  [Qwt](https://qwt.sourceforge.io/) library). If you've never tried this type of image viewing UI before, please give
  it a go, I think you'll like it.

- basic set of useful plugins for general detector type work
  - more detailed histogram with all the trimmings (bin size choice etc)
  - Quick FFT view
  - quick drawing of cutlines and profiles for review
  - ROIs with statistics (only rectangular for now)
  
- CCD engineering specific plugins which you might find useful
  - drawing of prescan and overscan regions by entering simple CCD geometry (or reading it from standard FITS headers)
  - basic built in overscan correction plugin
  - ability to open mosaics from separate files or FITS HDUs
  - A plugin which can slice raw images to helpful CCD amplifier layers from an Archon CCD controller by providing the
    tapline definitions

- Low friction ways of getting images to and from a python console for playing around with - FVoyager has an API exposed
  over 0MQ and extensive python bindings. In practice, this means you can load and pull numpy array images to and from
  your jupyter notebook or python console (including ROI definitions etc) without saving intermediate files first.

- Convenient way to view remote images - a separate headless program fvoyager_server serves image pixels and settings
  over ssh. The local images are drawn using a "pyramid" system (delivering more detailed tiles as you zoom in on an
  image), to make it reasonably speedy.

There are a few more to come, but the above are already implemented at least in basic form.


## More documentation (warning AI slop)


- [The manual](docs/index.md) (built as web pages with Sphinx: see [Building the manual](docs/BUILDING.md#building-the-manual))
- [Building FVoyager](docs/BUILDING.md)
- [Design](docs/DESIGN.md)
