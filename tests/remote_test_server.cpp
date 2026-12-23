// Headless remote API server for client tests (python/fvoyager/tests):
// a TargetStore behind a RemoteServer, no GUI.
//
//   fvoyager-test-server [--name NAME] [--runtime-dir DIR] [--root DIR]...
//
// Prints the connection file path on the first line of stdout once ready,
// then serves until stdin is closed (so a test harness stops it portably by
// closing the pipe).

#include "fv/core/remote/RemoteServer.h"
#include "fv/core/remote/TargetStore.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    using namespace fv::remote;
    ServerOptions options;
    options.serverName = "FVoyager test server";
    std::vector<std::filesystem::path> roots;   // files served (list_files, open_file); none: UNSUPPORTED
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--name" && i + 1 < argc) {
            options.name = argv[++i];
        } else if (arg == "--runtime-dir" && i + 1 < argc) {
            options.runtimeDir = argv[++i];
        } else if (arg == "--root" && i + 1 < argc) {
            roots.emplace_back(argv[++i]);
        } else {
            std::cerr << "usage: " << argv[0] << " [--name NAME] [--runtime-dir DIR] [--root DIR]...\n";
            return 2;
        }
    }

    try {
        TargetStore store;
        if (!roots.empty()) store.setFileRoots(roots);
        // No dispatcher: requests run on the server thread, the only thread
        // touching the store.
        RemoteServer server(store, {}, options);
        store.setListener([&](const std::string& t, TargetEvent e) { server.notifyTarget(t, e); });
        store.setRegionsListener([&](const std::string& t) { server.notifyRegions(t); });
        // A stand-in for the application's plugins: "test.echo" returns its
        // parameters and an array; "histogram.get" and "fft.get" fixed
        // results in those plugins' formats.
        store.setPluginHandler([](const std::string& plugin, const std::string& method,
                                  const std::string& params) -> PluginResult {
            const auto vector = [](const char* name, std::initializer_list<double> values) {
                dip::Image image({values.size()}, 1, dip::DT_DFLOAT);
                auto* p = static_cast<double*>(image.Origin());
                for (double v : values) *p++ = v;
                return LayerData{name, image, {}, {}, {}};
            };
            if (plugin.empty() && method == "list")
                return {R"({"plugins":[{"id":"test","name":"Test","methods":["echo"]},)"
                        R"({"id":"histogram","name":"Histogram","methods":["get","models"]},)"
                        R"({"id":"fft","name":"FFT","methods":["get"]}]})",
                        {}};
            if (plugin == "test" && method == "echo") return {params, {vector("ramp", {0, 1, 2})}};
            // A 2 × 1 RGBA image (red, green), or the bytes of a "file" of the format.
            if (plugin == "canvas" && method == "export") {
                const bool rgba = params.find("\"format\": \"rgba\"") != std::string::npos ||
                                  params.find("\"format\":\"rgba\"") != std::string::npos;
                const std::vector<std::uint8_t> bytes =
                    rgba ? std::vector<std::uint8_t>{255, 0, 0, 255, 0, 255, 0, 255}
                         : std::vector<std::uint8_t>{0x89, 'P', 'N', 'G'};
                dip::Image image({bytes.size()}, 1, dip::DT_UINT8);
                std::copy(bytes.begin(), bytes.end(), static_cast<std::uint8_t*>(image.Origin()));
                return {std::string(R"({"width":2,"height":1,"zoom":1,"area":[0,0,2,1],"format":")") +
                            (rgba ? "rgba" : "png") + "\"}",
                        {LayerData{"data", image, {}, {}, {}}}};
            }
            // With "fit" in the parameters, a Gaussian fit as the plugin sends it
            // (null for an unknown error), its curve and its covariance.
            if (plugin == "histogram" && method == "get" && params.find("\"fit\"") != std::string::npos)
                return {R"({"source":"image","target":"t","plane":0,"bins":2,"low":0,"high":2,"log":true,)"
                        R"("cumulative":false,"below":1,"above":0,"total":6,"fit":{"model":"gauss",)"
                        R"("names":["area","mu","sigma"],"values":{"area":5,"mu":0.9,"sigma":0.5},)"
                        R"("errors":{"area":2.2,"mu":null,"sigma":0},"fixed":{"area":false,"mu":false,"sigma":true},)"
                        R"("start":{"area":5,"mu":1,"sigma":0.5},"derived":{"FWHM":1.177},"statistic":"poisson",)"
                        R"("statistic_value":0.4,"ndf":0,"bins":2,"low":0,"high":2,"iterations":7,)"
                        R"("converged":true,"message":""}})",
                        {vector("edges", {0, 1, 2}), vector("counts", {3, 2}), vector("fit_x", {0, 1, 2}),
                         vector("fit_y", {1, 4, 1}), vector("fit_covariance", {4, 0, 0, 0, 0.01, 0, 0, 0, 0})}};
            if (plugin == "histogram" && method == "get")
                return {R"({"source":"image","target":"t","plane":0,"bins":2,"low":0,"high":2,"log":true,)"
                        R"("cumulative":false,"below":1,"above":0,"total":6})",
                        {vector("edges", {0, 1, 2}), vector("counts", {3, 2})}};
            if (plugin == "histogram" && method == "models")
                return {R"({"models":[{"id":"gauss","name":"Gaussian","description":"A peak",)"
                        R"("parameters":[{"name":"area","label":"area","unit":"counts","description":"pixels",)"
                        R"("lower":0},{"name":"mu","label":"μ","unit":"data","description":"centre"},)"
                        R"({"name":"sigma","label":"σ","unit":"data","description":"width","lower":0}]}]})",
                        {}};
            if (plugin == "fft" && method == "get")   // a 1-D spectrum of [1, 0, -1, 0]
                return {R"({"source":"histogram","title":"Histogram of t","kind":"1d","form":"polar",)"
                        R"("window":"none","subtract_mean":true,"error":"","spacing":0.5,"x_label":"value"})",
                        {vector("real", {0, 2, 0, 2}), vector("imag", {0, 0, 0, 0}),
                         vector("frequency", {-1, -0.5, 0, 0.5})}};
            throw RemoteError(RemoteError::Code::NotFound, "no plugin method " + plugin + "." + method);
        });

        std::cout << server.connectionFilePath().string() << std::endl;
        std::string line;
        while (std::getline(std::cin, line)) {
        }
    } catch (const std::exception& e) {
        std::cerr << "fvoyager-test-server: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
