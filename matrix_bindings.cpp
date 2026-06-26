#include <pybind11/pybind11.h>
#include <pybind11/stl.h>
#include <pybind11/numpy.h>
#include <stdexcept>

// matrix_wrapper.h already wraps its declarations in extern "C"
#include "matrix_wrapper.h"

namespace py = pybind11;

class MatrixController {
private:
    matrix_wrapper_t* wrapper;

public:
    MatrixController(int width, int height, int brightness = 50, int fps = 60,
                     int bit_depth = 8, double gamma = 2.2,
                     const std::string& tone_mapper = "aces",
                     int panel_width = -1, int panel_height = -1,
                     const std::string& pixel_order = "RGB",
                     int num_ports = 1, int num_chains = 1, int dither_level = 0,
                     int motion_blur_frames = 0, const std::string& image_mapper = "u",
                     const std::string& shader_file = "")
        : wrapper(nullptr) {

        int actual_panel_width  = (panel_width  == -1) ? width  : panel_width;
        int actual_panel_height = (panel_height == -1) ? height : panel_height;

        wrapper = matrix_wrapper_create(
            width, height, brightness, fps, bit_depth, gamma, tone_mapper.c_str(),
            actual_panel_width, actual_panel_height, pixel_order.c_str(),
            num_ports, num_chains, dither_level, motion_blur_frames,
            image_mapper.c_str(),
            shader_file.empty() ? nullptr : shader_file.c_str());

        if (!wrapper) {
            throw std::runtime_error("Failed to initialize matrix wrapper");
        }
    }

    ~MatrixController() {
        stop();
        if (wrapper) {
            matrix_wrapper_destroy(wrapper);
            wrapper = nullptr;
        }
    }

    // Non-copyable.
    MatrixController(const MatrixController&)            = delete;
    MatrixController& operator=(const MatrixController&) = delete;

    void start() {
        if (matrix_wrapper_is_running(wrapper)) return;
        if (!matrix_wrapper_start(wrapper)) {
            throw std::runtime_error("Failed to start matrix wrapper");
        }
    }

    void stop() {
        matrix_wrapper_stop(wrapper);
    }

    void set_pixel(int x, int y, int r, int g, int b) {
        matrix_wrapper_set_pixel(wrapper, x, y, r, g, b);
    }

    void clear() {
        matrix_wrapper_clear(wrapper);
    }

    // Require C-contiguous uint8_t array with shape (height, width, 3).
    void set_pixels(py::array_t<uint8_t, py::array::c_style | py::array::forcecast> pixels) {
        auto buf = pixels.request();
        if (buf.ndim != 3 || buf.shape[2] != 3) {
            throw std::runtime_error("Expected C-contiguous array with shape (height, width, 3)");
        }

        int h = static_cast<int>(buf.shape[0]);
        int w = static_cast<int>(buf.shape[1]);

        if (w != get_width() || h != get_height()) {
            throw std::runtime_error("Pixel array dimensions don't match scene dimensions");
        }

        // Array is guaranteed C-contiguous by the forcecast flag above.
        // Each row is width*3 bytes with no padding.
        const uint8_t* src = static_cast<const uint8_t*>(buf.ptr);
        for (int row = 0; row < h; row++) {
            for (int col = 0; col < w; col++) {
                const uint8_t* px = src + (row * w + col) * 3;
                matrix_wrapper_set_pixel(wrapper, col, row, px[0], px[1], px[2]);
            }
        }
    }

    // Push the current pixel buffer to the BCM mapper.
    // Call this after set_pixel() / set_pixels() to display the frame.
    void update() {
        matrix_wrapper_update(wrapper);
    }

    int  get_width()   const { return matrix_wrapper_get_width(wrapper); }
    int  get_height()  const { return matrix_wrapper_get_height(wrapper); }
    bool is_running()  const { return matrix_wrapper_is_running(wrapper); }
};

PYBIND11_MODULE(matrix_bindings, m) {
    m.doc() = "Python bindings for rpi-gpu-hub75-matrix library";

    py::class_<MatrixController>(m, "MatrixController")
        .def(py::init<int, int, int, int, int, double,
                      std::string, int, int, std::string,
                      int, int, int, int, std::string, std::string>(),
             py::arg("width"),
             py::arg("height"),
             py::arg("brightness")         = 50,
             py::arg("fps")                = 60,
             py::arg("bit_depth")          = 8,
             py::arg("gamma")              = 2.2,
             py::arg("tone_mapper")        = "aces",
             py::arg("panel_width")        = -1,
             py::arg("panel_height")       = -1,
             py::arg("pixel_order")        = "RGB",
             py::arg("num_ports")          = 1,
             py::arg("num_chains")         = 1,
             py::arg("dither_level")       = 0,
             py::arg("motion_blur_frames") = 0,
             py::arg("image_mapper")       = "u",
             py::arg("shader_file")        = "")
        .def("start",      &MatrixController::start)
        .def("stop",       &MatrixController::stop)
        .def("set_pixel",  &MatrixController::set_pixel)
        .def("clear",      &MatrixController::clear)
        .def("set_pixels", &MatrixController::set_pixels)
        .def("update",     &MatrixController::update,
             "Push pixel buffer to hardware (call after set_pixel/set_pixels)")
        .def("get_width",  &MatrixController::get_width)
        .def("get_height", &MatrixController::get_height)
        .def("is_running", &MatrixController::is_running);
}
