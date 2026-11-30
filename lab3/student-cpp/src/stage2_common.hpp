#pragma once

#include <cstddef>
#include <unordered_map>
#include <vector>

#include "aggregator.hpp"

namespace lab3::stage2 {

struct SearchPlan {
    std::vector<price_key> keys;
    std::vector<std::vector<std::size_t>> route_keys;

    static SearchPlan build(const search& s) {
        SearchPlan plan;
        std::unordered_map<price_key, std::size_t> key_index;
        plan.route_keys.resize(s.routes.size());
        for (std::size_t r = 0; r < s.routes.size(); ++r) {
            const auto& flights = s.routes[r].flights;
            plan.route_keys[r].reserve(flights.size());
            for (const auto& f : flights) {
                auto pk = f.key();
                auto [it, inserted] = key_index.emplace(pk, plan.keys.size());
                if (inserted) plan.keys.push_back(std::move(pk));
                plan.route_keys[r].push_back(it->second);
            }
        }
        return plan;
    }

    answer buildAnswer(const search& s, const std::vector<price_result>& results) const {
        std::vector<answer::route_result> out;
        out.reserve(s.routes.size());
        for (std::size_t r = 0; r < s.routes.size(); ++r) {
            const auto& flights = s.routes[r].flights;
            int32_t total_price = 0;
            bool no_seats = false;
            bool unpriced = false;
            for (std::size_t i = 0; i < flights.size(); ++i) {
                const auto& res = results[route_keys[r][i]];
                if (!res.ok()) {
                    unpriced = true;
                    continue;
                }
                const int32_t p = res.price_of(flights[i].id);
                if (p < 0) {
                    no_seats = true;
                    break;
                }
                total_price += p;
            }
            if (no_seats) out.push_back(answer::route_result::no_seats());
            else if (unpriced) out.push_back(answer::route_result::unpriced());
            else out.push_back(answer::route_result::priced(total_price));
        }
        return answer::of(s, std::move(out));
    }
};

}  // namespace lab3::stage2
