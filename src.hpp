#pragma once
// Do NOT include interface.h or definition.h here for OJ submission.
// You should not use those functions in runtime.h

#include <algorithm>
#include <cmath>
#include <vector>
#include <unordered_map>

namespace oj {

auto generate_tasks(const Description &desc) -> std::vector<Task> {
    const auto n = desc.task_count;
    std::vector<Task> tasks(n);

    // Prepare execution times: start from single.min and increase to satisfy sum_min if needed
    const auto et_min = desc.execution_time_single.min;
    const auto et_max = desc.execution_time_single.max;
    const auto sum_min = desc.execution_time_sum.min;
    const auto sum_max = desc.execution_time_sum.max;

    std::vector<time_t> execs(n, et_min);
    long long current_sum = static_cast<long long>(n) * static_cast<long long>(et_min);
    long long need = static_cast<long long>(sum_min) - current_sum;
    if (need > 0) {
        for (std::size_t i = 0; i < n && need > 0; ++i) {
            long long can_add = static_cast<long long>(et_max) - static_cast<long long>(execs[i]);
            long long add = std::min<long long>(can_add, need);
            execs[i] += static_cast<time_t>(add);
            need -= add;
        }
    }
    // Clamp total sum into [sum_min, sum_max] by ensuring we didn't exceed max
    current_sum = 0;
    for (auto v : execs) current_sum += v;
    if (current_sum > static_cast<long long>(sum_max)) {
        long long over = current_sum - static_cast<long long>(sum_max);
        for (std::size_t i = n; i-- > 0 && over > 0;) {
            long long can_sub = static_cast<long long>(execs[i]) - static_cast<long long>(et_min);
            long long sub = std::min<long long>(can_sub, over);
            execs[i] -= static_cast<time_t>(sub);
            over -= sub;
        }
    }

    // Prepare priorities: start from priority_single.min and raise to meet sum_min if needed
    const auto pr_min = desc.priority_single.min;
    const auto pr_max = desc.priority_single.max;
    const auto pr_sum_min = desc.priority_sum.min;
    const auto pr_sum_max = desc.priority_sum.max;

    std::vector<priority_t> pris(n, pr_min);
    long long pri_sum = static_cast<long long>(n) * static_cast<long long>(pr_min);
    if (pri_sum < static_cast<long long>(pr_sum_min)) {
        long long delta = static_cast<long long>(pr_sum_min) - pri_sum;
        for (std::size_t i = 0; i < n && delta > 0; ++i) {
            long long can_add = static_cast<long long>(pr_max) - static_cast<long long>(pris[i]);
            long long add = std::min<long long>(can_add, delta);
            pris[i] += static_cast<priority_t>(add);
            delta -= add;
        }
    } else if (pri_sum > static_cast<long long>(pr_sum_max)) {
        long long over = pri_sum - static_cast<long long>(pr_sum_max);
        for (std::size_t i = n; i-- > 0 && over > 0;) {
            long long can_sub = static_cast<long long>(pris[i]) - static_cast<long long>(pr_min);
            long long sub = std::min<long long>(can_sub, over);
            pris[i] -= static_cast<priority_t>(sub);
            over -= sub;
        }
    }

    // Determine a safe launch_time and deadline for each task
    const auto L = desc.deadline_time.min;
    const auto Dmax = desc.deadline_time.max;
    const double rate = std::pow(static_cast<double>(desc.cpu_count), PublicInformation::kAccel);

    for (std::size_t i = 0; i < n; ++i) {
        Task t{};
        t.launch_time = L;
        t.execution_time = execs[i];
        t.priority = pris[i];
        // Minimal required gap to make the task feasible
        double need_time = PublicInformation::kStartUp + PublicInformation::kSaving + (
            static_cast<double>(t.execution_time) / rate
        );
        long long gap = static_cast<long long>(std::ceil(need_time)) + 2; // strict margin
        long long ddl = static_cast<long long>(t.launch_time) + gap;
        if (ddl > static_cast<long long>(Dmax)) {
            // Clamp to range; if too tight, still keep within range
            ddl = static_cast<long long>(Dmax);
        }
        t.deadline = static_cast<time_t>(ddl);
        tasks[i] = t;
    }

    std::ranges::sort(tasks, {}, &Task::launch_time);
    return tasks;
}

} // namespace oj

namespace oj {

auto schedule_tasks(time_t time, std::vector<Task> list, const Description &desc) -> std::vector<Policy> {
    struct Meta { time_t deadline; time_t exec; priority_t pri; double done = 0; bool completed = false; };
    struct RRun { cpu_id_t k; time_t start; };
    struct RSave { cpu_id_t k; time_t finish; double contrib; };

    static std::unordered_map<task_id_t, Meta> metas;
    static std::unordered_map<task_id_t, RRun> running;
    static std::unordered_map<task_id_t, RSave> saving;
    static task_id_t next_id = 0;

    // Finalize savings that finished now
    for (auto it = saving.begin(); it != saving.end(); ) {
        if (it->second.finish == time) {
            auto id = it->first;
            metas[id].done += it->second.contrib;
            if (metas[id].done + 1e-9 >= metas[id].exec) metas[id].completed = true;
            it = saving.erase(it);
        } else {
            ++it;
        }
    }

    // Integrate new tasks with global ids [next_id, next_id + list.size())
    task_id_t first_id = next_id;
    for (std::size_t i = 0; i < list.size(); ++i) {
        task_id_t id = first_id + i;
        metas.try_emplace(id, Meta{ list[i].deadline, list[i].execution_time, list[i].priority, 0.0, false });
    }
    next_id += list.size();

    std::vector<Policy> out;

    const auto kStartUp = PublicInformation::kStartUp;
    const auto kSaving  = PublicInformation::kSaving;
    const double accel  = PublicInformation::kAccel;

    // Decide savings: save if last chance or already enough
    for (auto it = running.begin(); it != running.end(); ) {
        auto id = it->first;
        auto &r = it->second;
        auto &m = metas[id];
        bool must_save_now = (time + kSaving > m.deadline) ? false : (time >= (m.deadline >= kSaving ? m.deadline - kSaving : 0));
        double eff = 0.0;
        if (time > r.start + kStartUp) {
            eff = std::pow(double(r.k), accel) * double(time - r.start - kStartUp);
        }
        bool enough = (m.done + eff + 1e-9 >= m.exec);
        if ((m.deadline >= kSaving && must_save_now) || enough) {
            out.push_back(Saving{ id });
            saving[id] = RSave{ r.k, time + kSaving, eff };
            it = running.erase(it);
        } else {
            ++it;
        }
    }

    // Compute available CPUs
    long long used = 0;
    for (auto &kv : running) used += kv.second.k;
    for (auto &kv : saving) used += kv.second.k;
    long long avail = (long long)desc.cpu_count - used;
    if (avail < 0) avail = 0;

    // Build candidate list: not completed, not running, not saving
    std::vector<std::pair<task_id_t, Meta*>> cand;
    cand.reserve(metas.size());
    for (auto &[id, m] : metas) {
        if (m.completed) continue;
        if (running.count(id)) continue;
        if (saving.count(id)) continue;
        // If it's too late to even finish saving, skip
        if (time + kSaving > m.deadline) continue;
        cand.emplace_back(id, &m);
    }

    std::sort(cand.begin(), cand.end(), [](const auto &a, const auto &b){
        if (a.second->deadline != b.second->deadline) return a.second->deadline < b.second->deadline;
        return a.second->pri > b.second->pri;
    });

    // Launch with 1 CPU per task greedily
    for (auto &pr : cand) {
        if (avail <= 0) break;
        auto id = pr.first;
        auto &m = *pr.second;
        // Ensure we can accrue some effective time before last save
        if (time + kStartUp < (m.deadline >= kSaving ? m.deadline - kSaving : 0)) {
            out.push_back(Launch{ 1, id });
            running[id] = RRun{ 1, time };
            --avail;
        }
    }

    return out;
}

} // namespace oj
