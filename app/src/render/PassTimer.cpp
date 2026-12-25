#include "render/PassTimer.h"

#include "util/Log.h"

#include <algorithm>
#include <cstdlib>

namespace psr {

PassTimer *PassTimer::Get(ID3D11Device *device, ID3D11DeviceContext *context)
{
	static const bool wanted = [] {
		char text[8];
		size_t length = 0;
		return getenv_s(&length, text, sizeof(text), "DISTALINK_PASSES") == 0 && length > 0 && text[0] == '1';
	}();
	if(!wanted)
		return nullptr;
	static PassTimer timer;
	if(timer.device_ != device)
	{
		for(Set &set : timer.sets_)
			set = {};
		timer.open_ = false;
		timer.device_ = device;
		timer.context_ = context;
	}
	return &timer;
}

void PassTimer::Stamp()
{
	Set &set = sets_[at_];
	if(set.used >= set.stamps.size())
	{
		D3D11_QUERY_DESC desc{ D3D11_QUERY_TIMESTAMP, 0 };
		wil::com_ptr<ID3D11Query> query;
		if(FAILED(device_->CreateQuery(&desc, &query)))
			return;
		set.stamps.push_back(std::move(query));
	}
	context_->End(set.stamps[set.used++].get());
}

void PassTimer::Begin()
{
	if(open_)
		return;
	at_ = (at_ + 1) % static_cast<int>(std::size(sets_));
	Set &set = sets_[at_];
	if(set.pending)
		Read(set);
	if(!set.disjoint)
	{
		D3D11_QUERY_DESC desc{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
		if(FAILED(device_->CreateQuery(&desc, &set.disjoint)))
			return;
	}
	set.used = 0;
	set.names.clear();
	context_->Begin(set.disjoint.get());
	open_ = true;
	begun_++;
}

void PassTimer::Mark(const std::string &name)
{
	if(!open_)
		return;
	Stamp();
	sets_[at_].names.push_back(name);
}

void PassTimer::End()
{
	if(!open_)
		return;
	Stamp();
	context_->End(sets_[at_].disjoint.get());
	sets_[at_].pending = true;
	open_ = false;
	if(reportedMs_ == 0)
		reportedMs_ = GetTickCount64();
	else if(GetTickCount64() - reportedMs_ > 4000)
		Report();
}

void PassTimer::Read(Set &set)
{
	set.pending = false;
	D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint{};
	// (sixteen pictures later: it is there)
	if(context_->GetData(set.disjoint.get(), &disjoint, sizeof(disjoint), 0) != S_OK || disjoint.Disjoint || disjoint.Frequency == 0)
		return;
	UINT64 before = 0;
	for(size_t i = 0; i < set.used; i++)
	{
		UINT64 now = 0;
		if(context_->GetData(set.stamps[i].get(), &now, sizeof(now), 0) != S_OK)
			return;
		if(i > 0 && i - 1 < set.names.size())
		{
			Total &total = totals_[set.names[i - 1]];
			total.ms += static_cast<double>(now - before) * 1000.0 / static_cast<double>(disjoint.Frequency);
			total.passes++;
		}
		before = now;
	}
}

void PassTimer::Report()
{
	reportedMs_ = GetTickCount64();
	std::vector<std::pair<std::string, Total>> sorted(totals_.begin(), totals_.end());
	std::sort(sorted.begin(), sorted.end(), [](const auto &a, const auto &b) { return a.second.ms > b.second.ms; });
	double all = 0;
	for(const auto &entry : sorted)
		all += entry.second.ms;
	const double pictures = std::max(begun_ - static_cast<int>(std::size(sets_)), 1);
	LogInfo("passes", "{:.3f} ms per turn over {} turns", all / pictures, static_cast<int>(pictures));
	for(const auto &[name, total] : sorted)
		LogInfo("passes", "  {:28} {:7.3f} ms ({:.1f} passes)", name, total.ms / pictures, total.passes / pictures);
	totals_.clear();
	begun_ = static_cast<int>(std::size(sets_));
}

} // namespace psr
