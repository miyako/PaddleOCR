#!/usr/bin/env python3
"""Build the static inference SDK (Paddle Inference + OpenCV) from pinned sources.

  python3 -m pip install -r cli/deps/requirements.txt
  python3 cli/deps/build_sdk.py            # macOS arm64 or Windows x64, natively

Sources are fetched by commit from upstream.json. The result, build/sdk, holds
headers, static archives, sdk.cmake and sdk.json (inputs, tools, inventory). It is
reused while the inputs are unchanged, so CI can cache it by the same key.
Windows needs a Visual Studio 2022 C++ workload; its environment is located here.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
UPSTREAM = json.loads((HERE / "upstream.json").read_text(encoding="utf-8"))
WINDOWS = os.name == "nt"
MACOS_TARGET = "13.0"

# Only what a CPU inference build needs; distributed, GPU and compiler stacks
# (CINN, gloo, brpc, pybind, ...) are switched off below.
SUBMODULES = ["protobuf", "pocketfft", "gflags", "dlpack", "utf8proc", "warpctc", "warprnnt", "xxhash",
              "threadpool", "zlib", "glog", "eigen3", "openblas", "nlohmann_json", "yaml-cpp", "cryptopp",
              "cryptopp-cmake", "libuv", "sleef", "onednn", "xbyak"]
# Paddle resets some submodules by tag name, which a shallow fetch lacks.
SUBMODULE_TAGS = {"pocketfft": "release_for_eigen", "sleef": "3.6.1", "protobuf": "v21.12",
                  **({"openblas": "v0.3.7"} if WINDOWS else {})}

PADDLE_OPTIONS = {
    "CMAKE_BUILD_TYPE": "Release", "CMAKE_POLICY_VERSION_MINIMUM": "3.5", "PY_VERSION": "3.12",
    "WITH_GPU": "OFF", "WITH_PYTHON": "OFF", "WITH_TESTING": "OFF", "WITH_CPP_TEST": "OFF", "ON_INFER": "ON",
    "WITH_SHARED_PHI": "OFF", "WITH_SHARED_IR": "OFF", "WITH_DISTRIBUTE": "OFF", "WITH_CINN": "OFF",
    "WITH_CRYPTO": "OFF", "WITH_ONNXRUNTIME": "OFF", "WITH_NCCL": "OFF", "WITH_RCCL": "OFF",
    # Otherwise CMake clones every submodule, including gigabytes of GPU code.
    "WITH_SETUP_INSTALL": "ON",
    # MKLML exists only as a DLL, so BLAS is Accelerate (macOS) or OpenBLAS (Windows).
    "WITH_MKL": "OFF",
    **({"WITH_ONEDNN": "ON", "WITH_AVX": "ON", "MSVC_STATIC_CRT": "ON"} if WINDOWS else
       {"WITH_ARM": "ON", "WITH_AVX": "OFF", "CMAKE_OSX_ARCHITECTURES": "arm64",
        "CMAKE_OSX_DEPLOYMENT_TARGET": MACOS_TARGET}),
}

# Kernels in the lowered PP-OCRv6 and PP-LCNet programs, plus the executor's
# own data movement. Everything else stays unregistered and is not linked.
KERNELS = """
add assign assign_raw assign_value batch_norm batch_norm_ batch_norm_infer cast concat conv2d conv2d_add_act
conv2d_transpose data depthwise_conv2d dropout feed fetch flatten full full_ full_int_array full_like
gelu hardsigmoid hardswish layer_norm load_combine matmul mean mean_raw memcpy memcpy_d2h memcpy_h2d multiply nearest_interp
pool2d relu reshape scale shadow_feed shadow_output shape shape64 sigmoid slice softmax squeeze stack
swish transfer_layout transpose unsqueeze
""".split()

# oneDNN (Windows) only: the executor converts layouts by itself, and the fusion
# passes create a biased transposed convolution and fold batch normalization
# into convolution weights by running this arithmetic. No model names them.
ONEDNN_KERNELS = "conv2d_transpose_bias divide onednn_to_paddle_layout sqrt subtract".split()

# What the oneDNN kernels behind KERNELS and the fusion passes call.
ONEDNN_PRIMITIVES = """
BATCH_NORMALIZATION BINARY CONCAT CONVOLUTION DECONVOLUTION ELTWISE INNER_PRODUCT LAYER_NORMALIZATION MATMUL
POOLING REDUCTION REORDER RESAMPLING SOFTMAX SUM
""".split()

OPENCV_OPTIONS = {
    "CMAKE_BUILD_TYPE": "Release", "BUILD_LIST": "core,imgproc,imgcodecs", "BUILD_SHARED_LIBS": "OFF",
    "BUILD_WITH_STATIC_CRT": "ON", "CV_TRACE": "OFF",
    **{f"BUILD_{name}": "ON" for name in ("ZLIB", "PNG", "JPEG", "TIFF", "WEBP")},
    **{f"BUILD_{name}": "OFF" for name in (
        "TESTS", "PERF_TESTS", "EXAMPLES", "DOCS", "opencv_apps", "JAVA", "opencv_python2", "opencv_python3",
        "opencv_js", "ITT", "IPP_IW", "JASPER", "OPENJPEG", "OPENEXR", "PACKAGE")},
    **{f"WITH_{name}": "OFF" for name in (
        "IPP", "ITT", "OPENCL", "OPENCL_SVM", "OPENCLAMDFFT", "OPENCLAMDBLAS", "LAPACK", "EIGEN", "OPENEXR",
        "JASPER", "OPENJPEG", "IMGCODEC_GIF", "IMGCODEC_HDR", "IMGCODEC_SUNRASTER", "IMGCODEC_PXM",
        "IMGCODEC_PFM", "AVIF", "JPEGXL", "GDAL", "GDCM", "SPNG", "FFMPEG", "GSTREAMER", "V4L", "DSHOW", "MSMF",
        "DIRECTX", "DIRECTML", "VTK", "PROTOBUF", "ADE", "QUIRC", "FLATBUFFERS", "OBSENSOR", "1394", "TBB",
        "OPENMP", "HPX", "CUDA", "VULKAN", "AVFOUNDATION", "WIN32UI", "OPENVX", "KLEIDICV")},
    **({} if WINDOWS else {"CMAKE_OSX_ARCHITECTURES": "arm64", "CMAKE_OSX_DEPLOYMENT_TARGET": MACOS_TARGET}),
}


def run(*command, cwd=None, env=None, capture=False):
    print("+", " ".join(map(str, command)), flush=True)
    return subprocess.run(list(map(str, command)), cwd=cwd, env=env, check=True, text=True,
                          stdout=subprocess.PIPE if capture else None).stdout


def target():
    machine = platform.machine().lower()
    if platform.system() == "Darwin" and machine == "arm64":
        return "macos-arm64"
    if WINDOWS and machine in ("amd64", "x86_64"):
        return "windows-x64"
    raise SystemExit(f"no static inference SDK for {platform.system()}/{machine}; "
                     "build the CLI with -DPADDLE_OCR_INFERENCE=OFF")


def inputs_digest():
    digest = hashlib.sha256(target().encode())
    for name in ("build_sdk.py", "requirements.txt"):
        digest.update((HERE / name).read_bytes().replace(b"\r\n", b"\n"))
    digest.update(json.dumps(UPSTREAM["sources"], sort_keys=True).encode())
    return digest.hexdigest()


def environment():
    env = dict(os.environ)
    if not WINDOWS:
        # Third-party projects ignore Paddle's CMake setting and would otherwise
        # silently require the build machine's own macOS version.
        env["MACOSX_DEPLOYMENT_TARGET"] = MACOS_TARGET
        return env
    vswhere = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
    studio = run(vswhere, "-latest", "-version", "[17,18)", "-property", "installationPath", capture=True).strip()
    if not studio:
        raise SystemExit("Visual Studio 2022 with the C++ workload is required")
    script = Path(studio) / "VC/Auxiliary/Build/vcvars64.bat"
    output = subprocess.run(f'"{script}" >nul && set', shell=True, check=True, capture_output=True, text=True).stdout
    env = dict(line.split("=", 1) for line in output.splitlines() if "=" in line)
    env["CC"] = env["CXX"] = "cl"
    return env


def checkout(name, folder):
    source = UPSTREAM["sources"][name]
    if not (folder / ".git").exists():
        folder.mkdir(parents=True, exist_ok=True)
        run("git", "init", "-q", cwd=folder)
        run("git", "config", "core.autocrlf", "false", cwd=folder)
        run("git", "config", "core.longpaths", "true", cwd=folder)
        run("git", "remote", "add", "origin", source["repository"], cwd=folder)
    run("git", "fetch", "-q", "--depth", "1", "origin", source["revision"], cwd=folder)
    run("git", "checkout", "-q", "--force", "FETCH_HEAD", cwd=folder)
    if run("git", "rev-parse", "HEAD", cwd=folder, capture=True).strip() != source["revision"]:
        raise SystemExit(f"{name}: unexpected revision")


def substitute(path, old, new):
    """A patch that fails loudly when upstream moves, instead of half-applying."""
    text = path.read_text(encoding="utf-8")
    if text.count(old) != 1:
        raise SystemExit(f"{path}: expected exactly one match for {old!r}")
    path.write_text(text.replace(old, new), encoding="utf-8", newline="\n")


def patch_paddle(source):
    # These 16-bit types reach complex only through float; MSVC wants that spelled out.
    cascade = source / "paddle/phi/kernels/funcs/cascade_sum.h"
    substitute(cascade, "static_cast<Dst>(x_data[k])", "static_cast<Dst>(CastSource(x_data[k]))")
    substitute(cascade, "static_cast<Dst>(x_data[src])", "static_cast<Dst>(CastSource(x_data[src]))")
    substitute(cascade, "template <typename Src, typename Dst>\nvoid CastPreservingLayout(",
               "template <typename Src>\n"
               "auto CastSource(const Src& value) {\n"
               "  if constexpr (std::is_same_v<Src, phi::float16> || std::is_same_v<Src, phi::bfloat16>) {\n"
               "    return static_cast<float>(value);\n"
               "  } else {\n"
               "    return value;\n"
               "  }\n"
               "}\n\n"
               "template <typename Src, typename Dst>\nvoid CastPreservingLayout(")
    substitute(source / "paddle/common/CMakeLists.txt", "set(COMMON_BUILD_TYPE\n    SHARED", "set(COMMON_BUILD_TYPE\n    STATIC")
    if not WINDOWS:
        return
    # Everything is linked into one executable: nothing is imported or exported.
    for path in sorted((source / "paddle").rglob("*")):
        if path.suffix in (".h", ".cc", ".cpp") and path.is_file():
            data = path.read_bytes()
            changed = re.sub(rb"__declspec\(dll(?:im|ex)port\)", b"", data)
            if changed != data:
                path.write_bytes(changed)
    # Upstream links its static target against fewer modules here than elsewhere.
    substitute(source / "paddle/fluid/inference/CMakeLists.txt",
               "cc_library(paddle_inference DEPS ${fluid_modules} ${STATIC_INFERENCE_API}",
               "cc_library(paddle_inference DEPS ${phi_modules} ${ir_targets} ${fluid_modules} ${STATIC_INFERENCE_API}")
    # dynamic_loader.cc includes dirent.h, which an external project unpacks.
    substitute(source / "paddle/phi/backends/dynload/CMakeLists.txt",
               "    cc_library(\n      dynload_common static\n      SRCS ${DYNLOAD_COMMON_SRCS}\n      DEPS warpctc)\n",
               "    cc_library(\n      dynload_common static\n      SRCS ${DYNLOAD_COMMON_SRCS}\n      DEPS warpctc)\n"
               "    add_dependencies(dynload_common extern_dirent)\n")
    # A debugging message left in every mean; output belongs to the CLI's protocol.
    substitute(source / "paddle/phi/kernels/reduce_kernel_impl.cc",
               '  std::cout << "ReduceMeanCheckIfOneDNNSupport" << std::endl;\n', "")
    # The oneDNN executor cannot read the scale of a resize, a list of doubles.
    substitute(source / "paddle/fluid/framework/new_executor/instruction/onednn/onednn_instruction.cc",
               '  } else if (attr_type_name == "pir::ArrayAttribute<pir::FloatAttribute>") {\n',
               '  } else if (attr_type_name == "pir::ArrayAttribute<pir::DoubleAttribute>") {\n'
               "    std::vector<double> vec_res;\n"
               "    for (const auto& item : attr.dyn_cast<pir::ArrayAttribute>().AsVector()) {\n"
               "      vec_res.push_back(item.dyn_cast<pir::DoubleAttribute>().data());\n"
               "    }\n"
               "    return vec_res;\n"
               '  } else if (attr_type_name == "pir::ArrayAttribute<pir::FloatAttribute>") {\n')
    external = source / "cmake/external"
    substitute(external / "openblas.cmake", "-DBUILD_SHARED_LIBS=ON", "-DBUILD_SHARED_LIBS=OFF")
    onednn = external / "onednn.cmake"
    substitute(onednn, "${ONEDNN_INSTALL_DIR}/bin/mkldnn.lib", "${ONEDNN_INSTALL_DIR}/${LIBDIR}/dnnl.lib")
    # MSVC offers OpenMP only as a DLL (vcomp140), so oneDNN runs sequentially;
    # the CLI parallelizes over text lines instead.
    substitute(onednn, "             -DDNNL_BUILD_TESTS=OFF\n",
               "             -DDNNL_BUILD_TESTS=OFF\n"
               "             -DDNNL_LIBRARY_TYPE=STATIC\n"
               "             -DDNNL_CPU_RUNTIME=SEQ\n"
               "             -DDNNL_GPU_RUNTIME=NONE\n"
               "             -DONEDNN_BUILD_GRAPH=OFF\n"
               # Training code and unused primitives would exceed the signing limit.
               "             -DONEDNN_ENABLE_WORKLOAD=INFERENCE\n"
               f"             -DONEDNN_ENABLE_PRIMITIVE={'|'.join(ONEDNN_PRIMITIVES)}\n")
    substitute(onednn, "  PREFIX ${ONEDNN_PREFIX_DIR}\n", "  PREFIX ${ONEDNN_PREFIX_DIR}\n  LIST_SEPARATOR |\n")
    # Upstream drops /O2 here, which leaves oneDNN unoptimized and much larger.
    for flag in ("CFLAG_RELEASE", "CXXFLAG_RELEASE"):
        variable = "CMAKE_" + flag.replace("FLAG", "_FLAGS")
        substitute(onednn, f'string(REPLACE "/O2 " "" ONEDNN_{flag} "${{{variable}}}")',
                   f'set(ONEDNN_{flag} "${{{variable}}}")')
    substitute(onednn, 'set(BUILD_BYPRODUCTS_ARGS "")', "set(BUILD_BYPRODUCTS_ARGS ${ONEDNN_LIB})")
    text = onednn.read_text(encoding="utf-8")
    text, count = re.subn(r"if\(WIN32\)\n  set\(ONEDNN_SHARED_LIB .*?\nelse\(\)\n",
                          "if(WIN32)\n  set(ONEDNN_SHARED_LIB ${ONEDNN_LIB})\n"
                          "  add_custom_target(onednn_cmd ALL DEPENDS ${ONEDNN_PROJECT})\nelse()\n", text, flags=re.S)
    if count != 1:
        raise SystemExit("onednn.cmake: Windows DLL step not found")
    onednn.write_text(text, encoding="utf-8", newline="\n")


def kernel_list(source):
    """Registering a kernel is what keeps it linked; register only what can run."""
    names = set(KERNELS)
    if WINDOWS:
        names.update(ONEDNN_KERNELS)
        # Fused kernels, also introduced by those passes.
        for path in (source / "paddle/phi/kernels/fusion/onednn").glob("*.cc"):
            names.update(re.findall(r"PD_REGISTER_KERNEL\(\s*(\w+)", path.read_text(encoding="utf-8")))
    return ";".join(sorted(names))


def configure(source, build, options, env):
    run("cmake", "-S", source, "-B", build, "-G", "Ninja",
        *(f"-D{key}={value}" for key, value in options.items()), env=env)


def check_onednn(build):
    """A primitive that is left out fails only at run time, so compare what oneDNN was given."""
    cache = next((build / "third_party/onednn").rglob("CMakeCache.txt")).read_text(encoding="utf-8")
    enabled = re.search(r"^DNNL_ENABLE_PRIMITIVE:STRING=(.*)$", cache, re.M).group(1)
    if enabled.split(";") != ONEDNN_PRIMITIVES:
        raise SystemExit(f"oneDNN was configured with other primitives: {enabled}")


def build_paddle(work, jobs, env):
    source, build = work / "paddle", work / "paddle-build"
    checkout("paddle", source)
    run("git", "submodule", "update", "--init", "--force", "--depth", "1", "--jobs", "8", "--",
        *("third_party/" + name for name in SUBMODULES), cwd=source)
    for name, tag in SUBMODULE_TAGS.items():
        run("git", "tag", "-f", tag, cwd=source / "third_party" / name)
    patch_paddle(source)
    # Upstream creates these in the same execute_process() that writes to them;
    # CMake runs such commands concurrently, so the writers can come first.
    for name in ("inconsistent", "legacy"):
        (build / "paddle/phi/ops/yaml" / name).mkdir(parents=True, exist_ok=True)
    # An optional compiler cache saves time, never changes a result.
    cache = {"WITH_SCCACHE": "ON"} if WINDOWS and shutil.which("sccache") else {}
    configure(source, build, {**PADDLE_OPTIONS, **cache, "PYTHON_EXECUTABLE": Path(sys.executable).as_posix(),
                              "KERNEL_LIST": kernel_list(source)}, env)
    # A build takes hours: report every error of a run, not only the first.
    run("ninja", "-C", build, "-j", jobs, "-k", "0", "paddle_inference", env=env)
    if WINDOWS:
        check_onednn(build)
    return source, build


def build_opencv(work, jobs, env):
    source, build, prefix = work / "opencv", work / "opencv-build", work / "opencv-install"
    checkout("opencv", source)
    configure(source, build, {**OPENCV_OPTIONS, "CMAKE_INSTALL_PREFIX": prefix.as_posix()}, env)
    run("ninja", "-C", build, "-j", jobs, "install", env=env)
    return source, prefix


def assemble(sdk, paddle, build, opencv, prefix):
    if sdk.exists():
        shutil.rmtree(sdk)
    include, library = sdk / "include", sdk / "lib"
    library.mkdir(parents=True)
    api = paddle / "paddle/fluid/inference/api"
    for name, source in {
            **{f"paddle_{part}.h": api / f"paddle_{part}.h" for part in (
                "inference_api", "analysis_config", "api", "infer_declare", "tensor", "pass_builder")},
            "crypto/cipher.h": paddle / "paddle/fluid/framework/io/crypto/cipher.h",
            "paddle/common/macros.h": paddle / "paddle/common/macros.h"}.items():
        (include / name).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, include / name)
    header = next(prefix.rglob("opencv2/imgcodecs.hpp")).parent
    shutil.copytree(header, include / "opencv2")

    if WINDOWS:
        # Upstream's merged archive is a placeholder on Windows (size limit), so
        # collect the per-target archives it would have contained.
        archives = [path for path in sorted((build / "paddle").rglob("*.lib")) if path.stat().st_size > 2000]
        archives = [path for path in archives if path.name != "common_static.lib"]
    else:
        archives = [build / "paddle/fluid/inference/libpaddle_inference.a", build / "paddle/common/libcommon.a"]
    skip = re.compile(r"(protoc|protobuf-lite|gflags_nothreads|warpctc|warprnnt|lapack|blas\.|liblapack)")
    archives += [path for path in sorted((build / "third_party/install").rglob("*" + (".lib" if WINDOWS else ".a")))
                 if not skip.search(path.name) or path.name.startswith("openblas")]
    archives += sorted(prefix.rglob("*" + (".lib" if WINDOWS else ".a")))
    if WINDOWS:
        # Some dependencies also install the import library of a DLL (zlib.lib beside
        # zlibstatic.lib); linking one would make the executable need that DLL.
        archives = [path for path in archives if b"__IMPORT_DESCRIPTOR_" not in path.read_bytes()]
    inventory = []
    for index, path in enumerate(archives):
        # Prefixes keep equally named archives apart and the link order stable.
        name = f"{index:03d}-{path.name}"
        shutil.copyfile(path, library / name)
        inventory.append({"name": path.name, "size": path.stat().st_size,
                          "sha256": hashlib.sha256(path.read_bytes()).hexdigest()})
    system = ("shlwapi ws2_32 iphlpapi userenv psapi dbghelp ole32 shell32 user32 advapi32"
              if WINDOWS else '"-framework Accelerate"')
    definitions = f'PADDLE_OCR_PADDLE_VERSION="{UPSTREAM["sources"]["paddle"]["version"]}"' + (
        " PADDLE_OCR_ONEDNN" if WINDOWS else "")
    (sdk / "sdk.cmake").write_text(
        "add_library(paddle_ocr_sdk INTERFACE)\n"
        'file(GLOB sdk_archives "${CMAKE_CURRENT_LIST_DIR}/lib/*")\n'
        'target_include_directories(paddle_ocr_sdk SYSTEM INTERFACE "${CMAKE_CURRENT_LIST_DIR}/include")\n'
        f"target_link_libraries(paddle_ocr_sdk INTERFACE ${{sdk_archives}} {system})\n"
        f"target_compile_definitions(paddle_ocr_sdk INTERFACE {definitions})\n")

    licenses = sdk / "licenses"
    licenses.mkdir()
    for name, folder in {"Paddle": paddle, "OpenCV": opencv,
                         **{part: paddle / "third_party" / part for part in SUBMODULES}}.items():
        for path in sorted(folder.iterdir()):
            if path.is_file() and re.match(r"(?i)(licen[cs]e|copying|notice|copyright)", path.name):
                shutil.copyfile(path, licenses / f"{name}-{path.name}")
    for path in sorted((opencv / "3rdparty").glob("*/*")):
        if re.match(r"(?i)(licen[cs]e|copying|copyright)", path.name) and path.parent.name in (
                "libjpeg-turbo", "libpng", "libtiff", "libwebp", "zlib", "carotene"):
            shutil.copyfile(path, licenses / f"OpenCV-{path.parent.name}-{path.name}")
    return inventory


def version_line(*command, env):
    result = subprocess.run(command, env=env, capture_output=True, text=True, shell=WINDOWS)
    return (result.stdout + result.stderr).strip().splitlines()[0]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--work", type=Path, default=ROOT / "build/deps",
                        help="scratch folder; use a short path on Windows")
    parser.add_argument("--sdk", type=Path, default=ROOT / "build/sdk")
    parser.add_argument("--jobs", type=int, default=os.cpu_count())
    parser.add_argument("--key", action="store_true", help="print the cache key and exit")
    arguments = parser.parse_args()
    digest = inputs_digest()
    if arguments.key:
        print(digest)
        return
    sdk, work = arguments.sdk.resolve(), arguments.work.resolve()
    record = sdk / "sdk.json"
    if record.is_file() and json.loads(record.read_text())["inputs"] == digest:
        print(f"{sdk} is current")
        return
    env = environment()
    opencv, prefix = build_opencv(work, arguments.jobs, env)
    paddle, build = build_paddle(work, arguments.jobs, env)
    inventory = assemble(sdk, paddle, build, opencv, prefix)
    record.write_text(json.dumps({
        "inputs": digest, "target": target(),
        "compiler": version_line(*(["cl"] if WINDOWS else ["cc", "--version"]), env=env),
        "cmake": version_line("cmake", "--version", env=env),
        "paddle_options": PADDLE_OPTIONS, "opencv_options": OPENCV_OPTIONS, "archives": inventory}, indent=2) + "\n")
    print(sdk)


if __name__ == "__main__":
    main()
