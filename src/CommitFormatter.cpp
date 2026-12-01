#include "../include/CommitFormatter.h"

#include <iomanip>
#include <sstream>

namespace {

const char* const kWeekdayNames[] = {"Sun", "Mon", "Tue", "Wed",
                                     "Thu", "Fri", "Sat"};
const char* const kMonthNames[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                   "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

/**
 * 公历日期转“距 1970-01-01 的天数”（Howard Hinnant 的 days_from_civil 算法）。
 * 用它把本地时间和 UTC 时间都换算成“朴素秒数”，两者相减就是时区偏移，
 * 这样不依赖 timegm、strftime("%z") 等平台相关接口。
 */
long long daysFromCivil(int year, unsigned int month, unsigned int day) {
    year -= month <= 2 ? 1 : 0;
    const int era = (year >= 0 ? year : year - 399) / 400;
    const unsigned int yearOfEra =
        static_cast<unsigned int>(year - era * 400);
    const unsigned int dayOfYear =
        (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    const unsigned int dayOfEra =
        yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear;
    return static_cast<long long>(era) * 146097 + dayOfEra - 719468;
}

/// 把 std::tm 的字段当作“UTC 时间”换成 Unix 秒（不做时区转换）。
long long secondsSinceEpoch(const std::tm& time) {
    const long long days =
        daysFromCivil(time.tm_year + 1900,
                      static_cast<unsigned int>(time.tm_mon + 1),
                      static_cast<unsigned int>(time.tm_mday));
    return days * 86400LL + time.tm_hour * 3600LL + time.tm_min * 60LL
           + time.tm_sec;
}

} // namespace

std::string CommitFormatter::formatTimestamp(std::time_t timestamp) {
    // localtime/gmtime 可能返回指向静态缓冲区的指针，所以立刻拷贝成 std::tm。
    const std::tm localTime = *std::localtime(&timestamp);
    const std::tm utcTime = *std::gmtime(&timestamp);

    const long long offsetSeconds =
        secondsSinceEpoch(localTime) - secondsSinceEpoch(utcTime);
    const char sign = offsetSeconds < 0 ? '-' : '+';
    const long long absoluteOffset =
        offsetSeconds < 0 ? -offsetSeconds : offsetSeconds;
    const int offsetHours = static_cast<int>(absoluteOffset / 3600);
    const int offsetMinutes = static_cast<int>((absoluteOffset % 3600) / 60);

    std::ostringstream out;
    out << kWeekdayNames[localTime.tm_wday] << ' '
        << kMonthNames[localTime.tm_mon] << ' '
        << std::setfill('0')
        << std::setw(2) << localTime.tm_mday << ' '
        << std::setw(2) << localTime.tm_hour << ':'
        << std::setw(2) << localTime.tm_min << ':'
        << std::setw(2) << localTime.tm_sec << ' '
        << (localTime.tm_year + 1900) << ' '
        << sign << std::setw(2) << offsetHours
        << std::setw(2) << offsetMinutes;
    return out.str();
}

std::string CommitFormatter::formatEntry(const Commit& commit) {
    std::string result;
    result += "===\n";
    result += "commit " + commit.getId() + "\n";

    // 合并提交只多一行 Merge:，两个父提交各取前 7 位。
    if (commit.isMerge()) {
        result += "Merge: " + commit.getParent(0).substr(0, 7) + " "
                  + commit.getParent(1).substr(0, 7) + "\n";
    }

    result += "Date: " + formatTimestamp(commit.getTimestamp()) + "\n";

    // 消息原样输出（可以包含换行）；保证它在末尾有一个换行，
    // 再额外补一个空行，与 README 的日志格式一致。
    result += commit.getMessage();
    if (result.empty() || result.back() != '\n') {
        result += "\n";
    }
    result += "\n";
    return result;
}
