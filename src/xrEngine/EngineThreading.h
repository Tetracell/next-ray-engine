#pragma once

extern int ps_mt_rain_task; // device.cpp, console mt_rain_task

namespace XRay::Engine
{
	void PreRenderThread();
	void RainUpdateThread();
    void PreRenderPostTransformsThread();
	void CalculateBonesThread();
	void GameThread();
}
