/* Numeric date entry point for the shared offline maintenance views. */
static int days_in_month(int year, int month)
{
    static const unsigned char days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    int leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return days[month - 1] + (month == 2 && leap);
}

int schedule_next_date(int stamp, int months)
{
    int year = stamp / 10000;
    int month = stamp / 100 % 100;
    int day = stamp % 100;
    if (year < 1 || year > 9999 || month < 1 || month > 12 ||
        day < 1 || day > days_in_month(year, month) || months < 1 || months > 120000)
        return 0;
    int offset = month - 1 + months;
    year += offset / 12;
    month = offset % 12 + 1;
    if (year > 9999) return 0;
    int last = days_in_month(year, month);
    return year * 10000 + month * 100 + (day > last ? last : day);
}
