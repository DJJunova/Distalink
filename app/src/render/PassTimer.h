#pragma once

#include <windows.h>

#include <d3d11.h>
#include <wil/com.h>

#include <map>
#include <string>
#include <vector>

namespace psr {

/// Development aid (DISTALINK_PASSES=1): what each pass of the motion estimate and of the frame
/// generation takes the graphics card, in the log every few seconds. The time between two marks
/// goes to the first one's name. Costs nothing when it is not asked for: Get() is then null.
///
/// One thread, with the Direct3D device lock held.
class PassTimer
{
public:
	/// The one timer of the program, or nullptr.
	static PassTimer *Get(ID3D11Device *device, ID3D11DeviceContext *context);

	/// The passes of one picture begin, or go on; nothing is timed outside.
	void Begin();
	void Mark(const std::string &name);
	void End();

private:
	struct Set
	{
		wil::com_ptr<ID3D11Query> disjoint;
		std::vector<wil::com_ptr<ID3D11Query>> stamps;
		std::vector<std::string> names; // names[i]: from stamp i to stamp i + 1
		size_t used = 0;
		bool pending = false;
	};
	struct Total
	{
		double ms = 0;
		int passes = 0;
	};

	void Stamp();
	void Read(Set &set);
	void Report();

	ID3D11Device *device_ = nullptr;
	ID3D11DeviceContext *context_ = nullptr;
	Set sets_[16];
	int at_ = 0;
	bool open_ = false;
	std::map<std::string, Total> totals_;
	int begun_ = 0;
	ULONGLONG reportedMs_ = 0;
};

} // namespace psr
