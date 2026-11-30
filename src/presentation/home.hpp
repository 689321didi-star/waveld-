#pragma once
struct GpuInfo { bool success=false; char name[256]{}; };
enum class AppScreen { Intro0, SeisSim_GPU, SeisSim_3D, UserManual };
AppScreen drawHomeScreen(const GpuInfo&, int, int);
