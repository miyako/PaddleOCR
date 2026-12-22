#pragma once

#include "paddle_ocr/arguments.h"

namespace paddle_ocr {

// Runs one command and returns the process exit status; throws Error.
int run(const Arguments& arguments, const std::string& version);
int exit_code(const Error& error);

}  // namespace paddle_ocr
