#include "fv/core/BuildInfo.h"

#include "fv/core/version.h"
#include "fvoyager/v1/fvoyager.pb.h"

// pybind11 first: it works around MSVC debug builds requesting pythonXY_d.lib.
#include <pybind11/pybind11.h>

#include <QtGlobal>
#include <diplib.h>
#include <fitsio.h>
#include <hdf5.h>
#include <zmq.hpp>

#include <array>
#include <exception>
#include <functional>
#include <string_view>

namespace fv {

namespace {

std::string joinVersion(long major, long minor, long patch) {
    return std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch);
}

std::string cfitsioVersion() {
#if defined(CFITSIO_MAJOR) && defined(CFITSIO_MINOR) && defined(CFITSIO_MICRO)
    return joinVersion(CFITSIO_MAJOR, CFITSIO_MINOR, CFITSIO_MICRO);
#else
    float v = 0.0F;
    fits_get_version(&v);
    return std::to_string(v);
#endif
}

std::string hdf5Version() {
    unsigned major = 0, minor = 0, release = 0;
    H5get_libversion(&major, &minor, &release);
    return joinVersion(major, minor, release);
}

std::string zmqVersion() {
    auto [major, minor, patch] = zmq::version();
    return joinVersion(major, minor, patch);
}

std::string protobufVersion() {
#if defined(GOOGLE_PROTOBUF_VERSION)
    constexpr long v = GOOGLE_PROTOBUF_VERSION;
    return joinVersion(v / 1000000, (v / 1000) % 1000, v % 1000);
#else
    return "unknown";
#endif
}

// --- self-test checks: each returns an empty string on success --------------

std::string checkDiplib() {
    dip::Image img({16, 16}, 1, dip::DT_SFLOAT);
    img.Fill(3.0);
    double v = img.At(3, 5).As<double>();
    return v == 3.0 ? std::string{} : "DIPlib: unexpected pixel value " + std::to_string(v);
}

std::string checkCfitsio() {
    int status = 0;
    fitsfile* f = nullptr;
    fits_create_file(&f, "mem://", &status);
    long naxes[2] = {4, 4};
    fits_create_img(f, FLOAT_IMG, 2, naxes, &status);
    std::array<float, 16> out{};
    for (std::size_t i = 0; i < out.size(); ++i) out[i] = static_cast<float>(i);
    long first[2] = {1, 1};
    fits_write_pix(f, TFLOAT, first, static_cast<LONGLONG>(out.size()), out.data(), &status);
    std::array<float, 16> in{};
    int anynul = 0;
    fits_read_pix(f, TFLOAT, first, static_cast<LONGLONG>(in.size()), nullptr, in.data(), &anynul, &status);
    int closeStatus = 0;
    if (f) fits_close_file(f, &closeStatus);
    if (status != 0) {
        char text[FLEN_STATUS] = {};
        fits_get_errstatus(status, text);
        return std::string("CFITSIO: ") + text;
    }
    return in == out ? std::string{} : "CFITSIO: read-back mismatch";
}

std::string checkHdf5() {
    // Core driver without backing store: the "file" lives only in memory.
    hid_t fapl = H5Pcreate(H5P_FILE_ACCESS);
    H5Pset_fapl_core(fapl, 1 << 16, 0);
    hid_t file = H5Fcreate("fv-selftest.h5", H5F_ACC_TRUNC, H5P_DEFAULT, fapl);
    H5Pclose(fapl);
    if (file < 0) return "HDF5: could not create in-memory file";

    hsize_t dims[2] = {4, 4};
    hid_t space = H5Screate_simple(2, dims, nullptr);
    hid_t dset = H5Dcreate2(file, "data", H5T_NATIVE_FLOAT, space, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    std::array<float, 16> out{};
    for (std::size_t i = 0; i < out.size(); ++i) out[i] = static_cast<float>(i) * 0.5F;
    std::array<float, 16> in{};
    herr_t w = H5Dwrite(dset, H5T_NATIVE_FLOAT, H5S_ALL, H5S_ALL, H5P_DEFAULT, out.data());
    herr_t r = H5Dread(dset, H5T_NATIVE_FLOAT, H5S_ALL, H5S_ALL, H5P_DEFAULT, in.data());
    H5Dclose(dset);
    H5Sclose(space);
    H5Fclose(file);
    if (w < 0 || r < 0) return "HDF5: dataset write/read failed";
    return in == out ? std::string{} : "HDF5: read-back mismatch";
}

std::string checkZmq() {
    zmq::context_t ctx;
    zmq::socket_t server(ctx, zmq::socket_type::pair);
    zmq::socket_t client(ctx, zmq::socket_type::pair);
    server.bind("inproc://fv-selftest");
    client.connect("inproc://fv-selftest");
    constexpr std::string_view payload = "ping";
    client.send(zmq::buffer(payload), zmq::send_flags::none);
    zmq::message_t msg;
    auto received = server.recv(msg, zmq::recv_flags::none);
    if (!received || msg.to_string_view() != payload) return "ZeroMQ: inproc round-trip failed";
    return {};
}

std::string checkProtobuf() {
    fvoyager::v1::Ping ping;
    ping.set_nonce(42);
    ping.set_client("selftest");
    std::string wire;
    if (!ping.SerializeToString(&wire)) return "Protobuf: serialisation failed";
    fvoyager::v1::Ping back;
    if (!back.ParseFromString(wire)) return "Protobuf: parse failed";
    return (back.nonce() == 42 && back.client() == "selftest") ? std::string{} : "Protobuf: round-trip mismatch";
}

} // namespace

std::string version() {
    return FV_VERSION_STRING;
}

std::vector<ComponentVersion> coreComponentVersions() {
    return {
        {"Qt", std::string(qVersion()) + " (built with " QT_VERSION_STR ")"},
        {"DIPlib", dip::libraryInformation.version},
        {"CFITSIO", cfitsioVersion()},
        {"HDF5", hdf5Version()},
        {"ZeroMQ", zmqVersion()},
        {"Protobuf", protobufVersion()},
        {"Python (build)", PY_VERSION},
    };
}

std::string selfTest() {
    const std::array<std::pair<const char*, std::function<std::string()>>, 5> checks{{
        {"DIPlib", checkDiplib},
        {"CFITSIO", checkCfitsio},
        {"HDF5", checkHdf5},
        {"ZeroMQ", checkZmq},
        {"Protobuf", checkProtobuf},
    }};

    std::string failures;
    for (const auto& [name, check] : checks) {
        std::string error;
        try {
            error = check();
        } catch (const std::exception& e) {
            error = std::string(name) + ": exception: " + e.what();
        }
        if (!error.empty()) failures += error + "\n";
    }
    return failures;
}

} // namespace fv
