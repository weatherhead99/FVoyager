// fv::readColorMap / parseColorMap / writeColorMap / thinColorStops:
// colour map files in the formats they are shared in; fv::ColorMapLibrary:
// the maps known by name.
#include "fv/core/ColorMapFile.h"
#include "fv/core/ColorMapLibrary.h"

#include "testing.h"

#include <QFile>
#include <QTemporaryDir>

#include <cstdlib>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>

using namespace fv;
namespace fs = std::filesystem;

namespace {

bool near(const Rgba& a, const Rgba& b, int tolerance = 1) {
    return std::abs(a.r - b.r) <= tolerance && std::abs(a.g - b.g) <= tolerance && std::abs(a.b - b.b) <= tolerance &&
           std::abs(a.a - b.a) <= tolerance;
}

std::string table(const ColorMap& source, int rows, bool levels255) {
    std::string out;
    for (int i = 0; i < rows; ++i) {
        const Rgba c = source.colorAt(double(i) / (rows - 1));
        if (levels255)
            out += std::to_string(c.r) + " " + std::to_string(c.g) + " " + std::to_string(c.b) + "\n";
        else
            out += std::to_string(c.r / 255.0) + " " + std::to_string(c.g / 255.0) + " " + std::to_string(c.b / 255.0) + "\n";
    }
    return out;
}

} // namespace

int main() {
    fv::test::run("thin stops", [] {
        std::vector<ColorStop> line;
        for (int i = 0; i <= 10; ++i) {
            const auto v = static_cast<std::uint8_t>(i * 25);
            line.push_back(ColorStop{i / 10.0, Rgba{v, v, v, 255}});
        }
        const auto thin = thinColorStops(line);
        FV_CHECK(thin.size() == 2 && thin.front() == line.front() && thin.back() == line.back());

        std::vector<ColorStop> bend = {{0.0, Rgba{0, 0, 0, 255}}, {0.5, Rgba{255, 0, 0, 255}}, {1.0, Rgba{255, 255, 255, 255}}};
        FV_CHECK(thinColorStops(bend) == bend);

        // Both stops of a step stay, and each side is thinned on its own.
        std::vector<ColorStop> step = {{0.0, Rgba{0, 0, 0, 255}},     {0.25, Rgba{64, 64, 64, 255}},
                                       {0.5, Rgba{128, 128, 128, 255}}, {0.5, Rgba{255, 0, 0, 255}},
                                       {0.75, Rgba{255, 0, 0, 255}},    {1.0, Rgba{255, 0, 0, 255}}};
        const auto stepped = thinColorStops(step);
        FV_CHECK(stepped.size() == 4);
        FV_CHECK(stepped[1] == step[2] && stepped[2] == step[3]);
    });

    fv::test::run("plain tables", [] {
        const ColorMap grey = parseColorMap("0 0 0\n0.5 0.5 0.5\n1 1 1\n", "ramp.txt");
        FV_CHECK(grey.name() == "ramp");
        FV_CHECK(grey.stops().size() == 2);
        FV_CHECK(grey.colorAt(0.5) == (Rgba{128, 128, 128, 255}));

        // 0–255, commas, a comment, a header and an alpha column.
        const ColorMap fire = parseColorMap("# fire\nr,g,b,a\n0,0,0,0\n255,0,0,255\n255,255,0,255\n", "fire.csv");
        FV_CHECK(fire.stops().size() == 3);
        FV_CHECK(fire.stops()[0].color == (Rgba{0, 0, 0, 0}));
        FV_CHECK(fire.stops()[1].position == 0.5 && fire.stops()[1].color == (Rgba{255, 0, 0, 255}));

        // A 256-row table of a curved map comes back with fewer stops, to within one level.
        const ColorMap viridis = ColorMap::preset("viridis");
        for (bool levels255 : {true, false}) {
            const ColorMap read = parseColorMap(table(viridis, 256, levels255), "viridis.dat");
            FV_CHECK(read.stops().size() < 256 && read.stops().size() >= 5);
            bool close = true;
            for (int i = 0; i < 256; ++i) close = close && near(read.colorAt(i / 255.0), viridis.colorAt(i / 255.0), 2);
            FV_CHECK(close);
        }

        // ds9 .lut tables are text tables too.
        FV_CHECK(parseColorMap("0 0 0\n1 1 1\n", "ds9.lut").stops().size() == 2);
    });

    fv::test::run("index column", [] {
        // ImageJ's text LUT: Index Red Green Blue.
        std::string imagej = "Index\tRed\tGreen\tBlue\n";
        std::string noHeader, rgba;
        for (int i = 0; i < 256; ++i) {
            const std::string v = std::to_string(i);
            imagej += v + "\t" + v + "\t" + v + "\t" + std::to_string(255 - i) + "\n";
            noHeader += v + " " + v + " 0 " + std::to_string(255 - i) + "\n";
            rgba += v + " " + v + " " + v + " 255\n";   // red counts up too, but alpha is constant
        }
        const ColorMap a = parseColorMap(imagej, "imagej.txt");
        FV_CHECK(a.stops().size() == 2);
        FV_CHECK(a.stops().front().color == (Rgba{0, 0, 255, 255}) && a.stops().back().color == (Rgba{255, 255, 0, 255}));
        const ColorMap b = parseColorMap(noHeader, "noheader.txt");
        FV_CHECK(b.stops().front().color == (Rgba{0, 0, 255, 255}));
        const ColorMap c = parseColorMap(rgba, "grey.txt");
        FV_CHECK(c.stops().size() == 2);
        FV_CHECK(c.stops().back().color == (Rgba{255, 255, 255, 255}));
    });

    fv::test::run("ImageJ binary", [] {
        std::string lut(768, '\0');
        for (int i = 0; i < 256; ++i) {
            lut[std::size_t(i)] = static_cast<char>(i);              // red up
            lut[std::size_t(512 + i)] = static_cast<char>(255 - i);  // blue down
        }
        const ColorMap a = parseColorMap(lut, "redblue.lut");
        FV_CHECK(a.stops().size() == 2);
        FV_CHECK(a.stops().front().color == (Rgba{0, 0, 255, 255}) && a.stops().back().color == (Rgba{255, 0, 0, 255}));
        const ColorMap b = parseColorMap(std::string("ICOL") + std::string(28, '\0') + lut, "header.lut");
        FV_CHECK(b == a);
        FV_CHECK(parseColorMap(lut, "unknown.bin") == a);   // by content
    });

    fv::test::run("ds9 sao", [] {
        const std::string sao = "# SAOimage color table\nPSEUDOCOLOR\nRED:\n(0.0,0.0)(0.5,1.0)(1.0,1.0)\n"
                                "GREEN:\n(0.0,0.0)\n(1.0,1.0)\nBLUE:\n(0.0,1.0)(1.0,0.0)\n";
        const ColorMap m = parseColorMap(sao, "heat.sao");
        FV_CHECK(m.name() == "heat");
        FV_CHECK(m.stops().size() == 3);
        FV_CHECK(m.stops()[1].position == 0.5 && m.stops()[1].color == (Rgba{255, 128, 128, 255}));
        FV_CHECK(parseColorMap(sao, "heat") == m);   // by content
        FV_CHECK_THROWS(parseColorMap("PSEUDOCOLOR\nRED:\n(0,0)(1,1)\nGREEN:\n(0,0)(1,1)\n", "x.sao"), std::invalid_argument);
        FV_CHECK_THROWS(parseColorMap("PSEUDOCOLOR\nRED:\n(0,0\n", "x.sao"), std::invalid_argument);
    });

    fv::test::run("GMT cpt", [] {
        const std::string cpt = "# COLOR_MODEL = RGB\n0 0 0 0 10 255 0 0\n10 255/0/0 20 255/255/255 ; label\n"
                                "B 0 0 0\nF 255 255 255\nN 128 128 128\n";
        const ColorMap m = parseColorMap(cpt, "slices.cpt");
        FV_CHECK(m.stops().size() == 3);
        FV_CHECK(m.colorAt(0.25) == (Rgba{128, 0, 0, 255}));
        FV_CHECK(m.stops()[1].position == 0.5);

        // Grey levels, negative z, and a discrete table keeps its steps.
        FV_CHECK(parseColorMap("-5 0 5 255\n", "g.cpt").stops().size() == 2);
        const ColorMap discrete = parseColorMap("0 0 0 0 1 0 0 0\n1 255 0 0 2 255 0 0\n", "d.cpt");
        FV_CHECK(discrete.stops().size() == 4);
        FV_CHECK(discrete.colorAt(0.49) == (Rgba{0, 0, 0, 255}) && discrete.colorAt(0.51) == (Rgba{255, 0, 0, 255}));

        FV_CHECK_THROWS(parseColorMap("# COLOR_MODEL = HSV\n0 0 1 1 10 120 1 1\n", "h.cpt"), std::invalid_argument);
        FV_CHECK_THROWS(parseColorMap("0 black 1 white\n", "n.cpt"), std::invalid_argument);
        FV_CHECK_THROWS(parseColorMap("0 0-1-1 1 120-1-1\n", "hsv.cpt"), std::invalid_argument);
        FV_CHECK_THROWS(parseColorMap("B 0 0 0\n", "empty.cpt"), std::invalid_argument);
    });

    fv::test::run("ParaView JSON", [] {
        const std::string pv = R"([{"Name": "Cool to Warm", "ColorSpace": "Diverging",
            "RGBPoints": [-1, 0.23, 0.299, 0.754, 1, 0.706, 0.016, 0.15]}])";
        const ColorMap m = parseColorMap(pv, "cw.json");
        FV_CHECK(m.name() == "Cool to Warm");
        FV_CHECK(m.stops().size() == 2 && m.stops()[0].position == 0.0 && m.stops()[1].position == 1.0);
        FV_CHECK(m.stops()[0].color == (Rgba{59, 76, 192, 255}));

        // Opacity points at other positions than the colours.
        const ColorMap alpha = parseColorMap(
            R"({"Name": "a", "RGBPoints": [0, 0, 0, 0, 1, 1, 1, 1], "Points": [0, 0, 0.5, 0, 0.5, 1, 0.5, 0]})", "a.json");
        FV_CHECK(alpha.stops().size() == 3);
        FV_CHECK(alpha.stops()[1].color == (Rgba{128, 128, 128, 255}) && alpha.stops()[0].color.a == 0);

        FV_CHECK(parseColorMap(pv, "noext") == m);   // by content
        FV_CHECK_THROWS(parseColorMap("[{\"Name\": \"x\"}]", "x.json"), std::invalid_argument);
        FV_CHECK_THROWS(parseColorMap("[{\"RGBPoints\": [0, 0, 0]}]", "x.json"), std::invalid_argument);
        FV_CHECK_THROWS(parseColorMap("{not json", "x.json"), std::invalid_argument);
        FV_CHECK_THROWS(parseColorMap("<ColorMaps/>", "x.xml"), std::invalid_argument);
    });

    fv::test::run("save and read back", [] {
        const ColorMap mine({{0.0, Rgba{0, 0, 0, 0}},
                             {0.3, Rgba{10, 20, 30, 128}},
                             {0.3, Rgba{200, 0, 0, 255}},
                             {1.0, Rgba{255, 255, 255, 255}}},
                            "mine");
        const ColorMap back = parseColorMap(colorMapJson(mine), "whatever.json");
        FV_CHECK(back == mine);
        FV_CHECK(back.name() == "mine");
        const ColorMap opaque = ColorMap::preset("inferno");
        FV_CHECK(colorMapJson(opaque).find("\"Points\"") == std::string::npos);
        FV_CHECK(parseColorMap(colorMapJson(opaque), "x.json") == opaque);

        QTemporaryDir dir;
        FV_CHECK(dir.isValid());
        const fs::path file = fs::path(QFile::encodeName(dir.filePath(QStringLiteral("mine.json"))).toStdString());
        writeColorMap(mine, file);
        FV_CHECK(readColorMap(file) == mine);
        FV_CHECK(readColorMap(file).name() == "mine");
        FV_CHECK_THROWS(readColorMap(file.parent_path() / "missing.json"), std::runtime_error);
        FV_CHECK_THROWS(writeColorMap(mine, file.parent_path() / "no" / "such" / "dir.json"), std::runtime_error);
    });

    fv::test::run("bad tables", [] {
        FV_CHECK_THROWS(parseColorMap("0 0\n1 1\n", "x.txt"), std::invalid_argument);       // two columns
        FV_CHECK_THROWS(parseColorMap("0 0 0\n", "x.txt"), std::invalid_argument);          // one row
        FV_CHECK_THROWS(parseColorMap("0 0 0\n300 0 0\n", "x.txt"), std::invalid_argument); // above 255
        FV_CHECK_THROWS(parseColorMap("0 0 0\nred\n1 1 1\n", "x.txt"), std::invalid_argument);
        FV_CHECK_THROWS(parseColorMap("0 0 0\n1 1\n", "x.txt"), std::invalid_argument);     // ragged
        FV_CHECK_THROWS(parseColorMap("hello world\n", "x.unknown"), std::invalid_argument);
    });

    fv::test::run("library", [] {
        QTemporaryDir tmp;
        FV_CHECK(tmp.isValid());
        const fs::path dir = fs::path(QFile::encodeName(tmp.path()).toStdString()) / "colormaps";
        FV_CHECK(ColorMapLibrary(dir).ownNames().empty());   // no folder yet: no maps, no problems
        FV_CHECK(ColorMapLibrary(dir).problems().empty());
        fs::create_directories(dir);

        const ColorMap lajolla({{0.0, Rgba{255, 255, 200, 255}}, {1.0, Rgba{25, 25, 0, 255}}}, "lajolla");
        writeColorMap(lajolla, dir / "a.json");
        writeColorMap(ColorMap(lajolla.stops(), "viridis"), dir / "b.json");   // a preset's name: named "b"
        writeColorMap(ColorMap(lajolla.stops(), "lajolla"), dir / "c.json");   // taken: named "c"
        writeColorMap(ColorMap(lajolla.stops(), "x_r"), dir / "d_r.json");     // no free name
        {
            QFile junk(QFile::decodeName(QByteArray::fromStdString((dir / "bad.json").string())));
            FV_CHECK(junk.open(QIODevice::WriteOnly));
            junk.write("{nope");
        }
        writeColorMap(lajolla, dir / "notes.md");   // not a colour map format: not looked at
        {
            QFile sao(QFile::decodeName(QByteArray::fromStdString((dir / "heat.sao").string())));
            FV_CHECK(sao.open(QIODevice::WriteOnly));
            sao.write("PSEUDOCOLOR\nRED:\n(0,0)(1,1)\nGREEN:\n(0,0)(1,1)\nBLUE:\n(0,0)(1,1)\n");
        }   // any format readColorMap() reads is taken in, named by its file

        ColorMapLibrary lib(dir);
        FV_CHECK((lib.ownNames() == std::vector<std::string>{"b", "c", "heat", "lajolla"}));
        FV_CHECK(lib.problems().size() == 2);
        FV_CHECK(lib.names().size() == ColorMap::presetNames().size() + 4);
        FV_CHECK(lib.find("heat") == ColorMap::preset("grey"));
        FV_CHECK(lib.names().front() == ColorMap::presetNames().front() && lib.names().back() == "lajolla");
        FV_CHECK(lib.isOwn("lajolla") && !lib.isOwn("viridis") && !lib.isOwn("lajolla_r"));

        FV_CHECK(lib.find("lajolla") == lajolla && lib.find("lajolla")->name() == "lajolla");
        FV_CHECK(lib.find("lajolla_r") == lajolla.reversed() && lib.find("lajolla_r")->name() == "lajolla_r");
        FV_CHECK(lib.find("viridis") == ColorMap::preset("viridis"));   // presets win
        FV_CHECK(lib.find("grey_r") == ColorMap::preset("grey_r"));
        FV_CHECK(!lib.find("nope") && !lib.contains("nope_r") && lib.contains("b_r"));
        FV_CHECK(lib.fileOf("c") == dir / "c.json" && !lib.fileOf("viridis"));

        // Saving: a new map, then the same name again replaces it in its file.
        const ColorMap red({{0.0, Rgba{0, 0, 0, 255}}, {1.0, Rgba{255, 0, 0, 255}}});
        const fs::path mine = lib.save(red, "my map/1");
        FV_CHECK(mine == dir / "my map_1.json" && fs::exists(mine));
        FV_CHECK(lib.find("my map/1") == red);
        const ColorMap blue({{0.0, Rgba{0, 0, 0, 255}}, {1.0, Rgba{0, 0, 255, 255}}});
        FV_CHECK(lib.save(blue, "my map/1") == mine);
        FV_CHECK(lib.find("my map/1") == blue);
        // A file of that name that the library does not know of is left alone.
        writeColorMap(ColorMap(red.stops(), "e"), dir / "e.json");
        FV_CHECK(lib.save(red, "e") == dir / "e-2.json");
        FV_CHECK_THROWS(lib.save(red, "viridis"), std::invalid_argument);
        FV_CHECK_THROWS(lib.save(red, "red_r"), std::invalid_argument);
        FV_CHECK_THROWS(lib.save(red, ""), std::invalid_argument);
        FV_CHECK_THROWS(ColorMapLibrary().save(red, "x"), std::logic_error);

        const ColorMapLibrary again(dir);   // what was saved is read back
        FV_CHECK(again.find("my map/1") == blue);
        // e-2.json comes first and takes "e"; e.json then has no free name.
        FV_CHECK((again.ownNames() == std::vector<std::string>{"b", "c", "e", "heat", "lajolla", "my map/1"}));
        FV_CHECK(again.problems().size() == 3);

        // The shared library resolves names for the remote API and the window.
        FV_CHECK(!namedColorMap("lajolla") && namedColorMap("magma_r") == ColorMap::preset("magma_r"));
        ColorMapLibrary::setShared(std::make_shared<ColorMapLibrary>(dir));
        FV_CHECK(namedColorMap("lajolla") == lajolla);
        ColorMapLibrary::setShared(nullptr);
        FV_CHECK(!namedColorMap("lajolla"));
    });

    return fv::test::report();
}
