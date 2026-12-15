cmake_minimum_required(VERSION 3.10)


# Project definition
project(FVoyager LANGUAGES CXX)

# --- DEPENDENCY CONFIGURATION ---

# 1. Qt Widgets (Required by Qwt)
find_package(Qt6 COMPONENTS Widgets REQUIRED)
find_package(Qwt REQUIRED)
