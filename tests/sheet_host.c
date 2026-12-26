// SPDX-License-Identifier: GPL-3.0-or-later
// Tests the engine of Sheets: tools/dev/ctest.sh tests/sheet_host.c [SEED SECONDS]
// First results that are known, then random changes: undo must bring everything back, and every formula must agree with
// a book built from nothing.
#include "sheet.h"
static int bad, count;
static struct book *B;

static void show(struct val v, const char *fmt, char *o, int n) {
    if (v.t == V_NUM && !fmt) snprintf(o, n, "%.10g", v.n);
    else fmt_val(o, n, &v, fmt, NULL);
}

static void want(const char *f, const char *w) {
    char o[600];
    show(bk_try(B, 0, 99, 25, f), NULL, o, sizeof(o));
    count++;
    if (strcmp(o, w)) {
        bad++;
        printf("BAD  =%s gives \"%s\", should be \"%s\"\n", f, o, w);
    }
}

static void form(double v, const char *f, const char *w) {
    char o[600];
    struct val x = { .t = V_NUM };
    x.n = v;
    fmt_val(o, sizeof(o), &x, f, NULL);
    count++;
    if (strcmp(o, w)) {
        bad++;
        printf("BAD  %.15g as %s gives \"%s\", should be \"%s\"\n", v, f, o, w);
    }
}

static void type(const char *t, const char *w, const char *wf) {
    const char *f;
    struct val v = typed(t, &f);
    char o[600];
    if (v.t == V_NUM) snprintf(o, sizeof(o), "%.10g", v.n);
    else fmt_val(o, sizeof(o), &v, NULL, NULL);
    count++;
    if (strcmp(o, w) || strcmp(f ? f : "", wf)) {
        bad++;
        printf("BAD  typed %s gives \"%s\" (%s), should be \"%s\" (%s)\n", t, o, f ? f : "", w, wf);
    }
}

static void shift(const char *f, struct shift s, const char *w) {
    char *n = fm_shift(f, &s);
    count++;
    if (strcmp(n ? n : f, w)) {
        bad++;
        printf("BAD  %s becomes %s, should be %s\n", f, n ? n : f, w);
    }
    free(n);
}

static void put_at(const char *at, const char *text) {
    struct area g;
    area_parse(at, &g);
    cell_type(B, 0, g.r0, g.c0, text);
}

static void is(const char *at, const char *w) {
    struct area g;
    area_parse(at, &g);
    char o[600];
    struct val v;
    cell_text(B, B->cur, g.r0, g.c0, o, sizeof(o), NULL, &v);
    count++;
    if (strcmp(o, w)) {
        bad++;
        printf("BAD  %s shows \"%s\", should be \"%s\"\n", at, o, w);
    }
}

static struct area A(const char *s) {
    struct area g = { 0 };
    area_parse(s, &g);
    return g;
}

static void

known(void) {
    static const char *const D[][6] = { { "Name", "City", "Age", "Pay", "Start", "Ok" },
        { "Anna", "Berlin", "31", "2500.5", "2020-01-15", "TRUE" },
        { "Ben", "Paris", "45", "3100", "2018-07-01", "FALSE" },
        { "Carla", "Berlin", "28", "1900", "2022-11-30", "TRUE" },
        { "David", "Rome", "39", "2750", "2019-03-05", "TRUE" },
        { "Eva", "Paris", "52", "4000", "2011-09-17", "FALSE" } };
    for (int r = 0; r < 6; r++)
        for (int c = 0; c < 6; c++) cell_type(B, 0, r, c, D[r][c]);
    for (int i = 0; i < 10; i++) {
        char t[8];
        snprintf(t, 8, "%d", (i + 1) * 10);
        cell_type(B, 0, i, 7, t);
    }
    static const char *const T[][2] = { { "1+2*3", "7" }, { "-2^2", "4" }, { "2^3^2", "64" }, { "(1+2)*3", "9" },
        { "10%", "0.1" }, { "50%*200", "100" }, { "1/0", "#DIV/0!" }, { "\"a\"&\"b\"&1", "ab1" }, { "1=1", "TRUE" },
        { "\"a\"=\"A\"", "TRUE" }, { "0.1+0.2=0.3", "TRUE" }, { "0.1+0.2-0.3", "0" }, { "1<\"a\"", "TRUE" },
        { "\"3\"+4", "7" }, { "\"x\"+4", "#VALUE!" }, { "TRUE+1", "2" }, { "--\"5\"", "5" }, { "2>=2", "TRUE" },
        { "2<>2", "FALSE" }, { "SUM(H1:H10)", "550" }, { "SUM(H:H)", "550" }, { "SUM(H1:H3,100,\"5\")", "165" },
        { "AVERAGE(H1:H10)", "55" }, { "MIN(H1:H10)", "10" }, { "MAX(H1:H10,1000)", "1000" }, { "COUNT(A1:F6)", "15" },
        { "COUNTA(A1:F6)", "36" }, { "COUNTBLANK(G1:H10)", "10" }, { "PRODUCT(1,2,3,4)", "24" }, { "SUMSQ(3,4)", "25" },
        { "MEDIAN(H1:H10)", "55" }, { "SUMPRODUCT(C2:C6,D2:D6)", "585465.5" },
        { "SUMPRODUCT((B2:B6=\"Berlin\")*(D2:D6))", "4400.5" }, { "SUMPRODUCT(--(C2:C6>30))", "4" },
        { "SUM((C2:C6>30)*1)", "4" }, { "SUM(IF(B2:B6=\"Paris\",D2:D6,0))", "7100" },
        { "MAX(IF(B2:B6=\"Paris\",D2:D6))", "4000" }, { "SUM(LEN(A2:A6))", "20" },
        { "SUMIF(B2:B6,\"Berlin\",D2:D6)", "4400.5" }, { "SUMIF(C2:C6,\">39\")", "97" },
        { "SUMIF(B:B,\"Paris\",D:D)", "7100" }, { "COUNTIF(B2:B6,\"P*\")", "2" }, { "COUNTIF(B2:B6,\"<>Paris\")", "3" },
        { "COUNTIF(C2:C6,\">=39\")", "3" }, { "COUNTIF(A1:A10,\"\")", "4" },
        { "COUNTIFS(B2:B6,\"Berlin\",C2:C6,\"<30\")", "1" }, { "SUMIFS(D2:D6,B2:B6,\"Paris\",C2:C6,\">50\")", "4000" },
        { "AVERAGEIF(B2:B6,\"Paris\",D2:D6)", "3550" }, { "AVERAGEIFS(D2:D6,B2:B6,\"Nowhere\")", "#DIV/0!" },
        { "MAXIFS(D2:D6,B2:B6,\"Berlin\")", "2500.5" }, { "MINIFS(D2:D6,F2:F6,TRUE)", "1900" },
        { "COUNTIF(A2:A6,\"?e*\")", "1" }, { "VLOOKUP(\"Carla\",A2:D6,4,FALSE)", "1900" },
        { "VLOOKUP(\"Zoe\",A2:D6,4,FALSE)", "#N/A" }, { "VLOOKUP(35,H1:H10,1)", "30" },
        { "HLOOKUP(\"Pay\",A1:F6,3,FALSE)", "3100" }, { "INDEX(A1:F6,3,2)", "Paris" }, { "INDEX(A2:A6,4)", "David" },
        { "MATCH(\"Rome\",B2:B6,0)", "4" }, { "MATCH(45,H1:H10,1)", "4" },
        { "INDEX(A2:A6,MATCH(MAX(D2:D6),D2:D6,0))", "Eva" }, { "SUM(INDEX(A1:F6,0,3))", "195" },
        { "SUM(H1:INDEX(H1:H10,3))", "60" }, { "XLOOKUP(\"Ben\",A2:A6,C2:C6)", "45" },
        { "XLOOKUP(\"Zoe\",A2:A6,C2:C6,\"none\")", "none" }, { "XLOOKUP(44,H1:H10,H1:H10,,-1)", "40" },
        { "XLOOKUP(44,H1:H10,H1:H10,,1)", "50" }, { "LOOKUP(25,H1:H10)", "20" }, { "CHOOSE(2,\"a\",\"b\",\"c\")", "b" },
        { "SUM(OFFSET(H1,2,0,3,1))", "120" }, { "INDIRECT(\"H\"&3)", "30" }, { "SUM(INDIRECT(\"H1:H4\"))", "100" },
        { "ROW(B7)", "7" }, { "COLUMN(B7)", "2" }, { "ROWS(A1:C9)", "9" }, { "COLUMNS(A1:C9)", "3" },
        { "ADDRESS(3,28)", "$AB$3" }, { "ADDRESS(3,2,4)", "B3" }, { "ROW()", "100" }, { "COLUMN()", "26" },
        { "SUM(TRANSPOSE(H1:H3))", "60" }, { "XMATCH(30,H1:H10)", "3" }, { "IF(1>2,\"a\",\"b\")", "b" },
        { "IF(FALSE,1)", "FALSE" }, { "IFERROR(1/0,\"x\")", "x" }, { "IFNA(NA(),3)", "3" },
        { "IFS(1>2,\"a\",TRUE,\"b\")", "b" }, { "SWITCH(3,1,\"a\",3,\"c\",\"z\")", "c" },
        { "SWITCH(9,1,\"a\",\"z\")", "z" }, { "AND(TRUE,1>0)", "TRUE" }, { "OR(FALSE,0)", "FALSE" },
        { "XOR(TRUE,TRUE,TRUE)", "TRUE" }, { "NOT(TRUE)", "FALSE" }, { "ISNUMBER(H1)", "TRUE" },
        { "ISTEXT(A2)", "TRUE" }, { "ISBLANK(G1)", "TRUE" }, { "ISERROR(1/0)", "TRUE" }, { "ISNA(1/0)", "FALSE" },
        { "ISEVEN(4)", "TRUE" }, { "TYPE(\"a\")", "2" }, { "LEN(\"Größe\")", "5" }, { "LEFT(\"Größe\",3)", "Grö" },
        { "RIGHT(\"Größe\",2)", "ße" }, { "MID(\"abcdef\",2,3)", "bcd" }, { "UPPER(\"straße äö\")", "STRAßE ÄÖ" },
        { "LOWER(\"ÄBC\")", "äbc" }, { "PROPER(\"john o'neil SMITH\")", "John O'neil Smith" },
        { "TRIM(\"  a   b \")", "a b" }, { "CONCATENATE(\"a\",1,TRUE)", "a1TRUE" }, { "CONCAT(A2:A4)", "AnnaBenCarla" },
        { "TEXTJOIN(\", \",TRUE,A2:A4,\"\",\"x\")", "Anna, Ben, Carla, x" }, { "FIND(\"c\",\"abcabc\",4)", "6" },
        { "SEARCH(\"C?b\",\"xxcab\")", "3" }, { "FIND(\"z\",\"abc\")", "#VALUE!" },
        { "SUBSTITUTE(\"a-b-c\",\"-\",\"+\")", "a+b+c" }, { "SUBSTITUTE(\"a-b-c\",\"-\",\"+\",2)", "a-b+c" },
        { "REPLACE(\"abcdef\",2,3,\"X\")", "aXef" }, { "REPT(\"ab\",3)", "ababab" }, { "EXACT(\"a\",\"A\")", "FALSE" },
        { "TEXT(1234.567,\"#,##0.00\")", "1,234.57" },
        { "TEXT(DATE(2026,12,24),\"dddd, d mmmm yyyy\")", "Thursday, 24 December 2026" }, { "VALUE(\"12%\")", "0.12" },
        { "CHAR(65)", "A" }, { "UNICODE(\"€\")", "8364" }, { "UNICHAR(8364)", "€" },
        { "NUMBERVALUE(\"1.234,5\",\",\",\".\")", "1234.5" }, { "FIXED(1234.5,1)", "1,234.5" },
        { "\"a\"\"b\"", "a\"b" }, { "ROUND(1.005,2)", "1.01" }, { "ROUND(2.5,0)", "3" }, { "ROUND(-2.5,0)", "-3" },
        { "ROUND(1234,-2)", "1200" }, { "ROUND(1250,-2)", "1300" }, { "ROUNDUP(1.21,1)", "1.3" },
        { "ROUNDUP(1.2,1)", "1.2" }, { "ROUNDDOWN(-1.29,1)", "-1.2" }, { "TRUNC(3.99)", "3" }, { "INT(-3.2)", "-4" },
        { "MOD(-3,2)", "1" }, { "MOD(3,-2)", "-1" }, { "CEILING(4.1,2)", "6" }, { "FLOOR(4.9,2)", "4" },
        { "MROUND(10,3)", "9" }, { "EVEN(3)", "4" }, { "ODD(2)", "3" }, { "ABS(-3)", "3" }, { "SQRT(16)", "4" },
        { "SQRT(-1)", "#NUM!" }, { "LN(0)", "#NUM!" }, { "LOG(8,2)", "3" }, { "LOG10(1000)", "3" }, { "EXP(0)", "1" },
        { "FACT(5)", "120" }, { "COMBIN(49,6)", "13983816" }, { "PERMUT(5,2)", "20" }, { "GCD(12,18)", "6" },
        { "LCM(4,6)", "12" }, { "QUOTIENT(17,5)", "3" }, { "ROUND(DEGREES(PI()),6)", "180" },
        { "ROUND(ATAN2(1,1)*4,6)", "3.141593" }, { "ROUND(STDEV(H1:H10),4)", "30.2765" },
        { "ROUND(STDEV.P(H1:H10),4)", "28.7228" }, { "ROUND(VAR(H1:H10),4)", "916.6667" }, { "VAR.P(H1:H10)", "825" },
        { "MODE(1,2,2,3,3)", "2" }, { "LARGE(H1:H10,2)", "90" }, { "SMALL(H1:H10,3)", "30" },
        { "PERCENTILE(H1:H10,0.9)", "91" }, { "QUARTILE(H1:H10,1)", "32.5" }, { "RANK(30,H1:H10)", "8" },
        { "RANK(30,H1:H10,1)", "3" }, { "GEOMEAN(2,8)", "4" }, { "HARMEAN(1,1)", "1" },
        { "ROUND(CORREL(C2:C6,D2:D6),4)", "0.9667" }, { "SLOPE({2,4,6},{1,2,3})", "2" },
        { "INTERCEPT({3,5,7},{1,2,3})", "1" }, { "FORECAST(4,{3,5,7},{1,2,3})", "9" },
        { "ROUND(NORM.S.DIST(1.96,TRUE),4)", "0.975" }, { "ROUND(NORM.S.INV(0.975),4)", "1.96" },
        { "ROUND(NORM.DIST(5,5,2,FALSE),4)", "0.1995" }, { "YEAR(E2)", "2020" }, { "MONTH(E2)", "1" },
        { "DAY(E2)", "15" }, { "E3-E2", "-563" }, { "DATE(2024,2,30)", "45352" }, { "DATE(2024,14,1)", "45689" },
        { "WEEKDAY(DATE(2026,12,24))", "5" }, { "WEEKDAY(DATE(2026,12,24),2)", "4" },
        { "WEEKNUM(DATE(2026,12,24))", "52" }, { "ISOWEEKNUM(DATE(2027,1,1))", "53" },
        { "TEXT(EDATE(DATE(2024,1,31),1),\"yyyy-mm-dd\")", "2024-02-29" },
        { "TEXT(EOMONTH(DATE(2024,1,31),-2),\"yyyy-mm-dd\")", "2023-11-30" },
        { "DAYS(DATE(2024,3,1),DATE(2024,2,1))", "29" }, { "DATEDIF(DATE(2000,5,20),DATE(2026,5,19),\"Y\")", "25" },
        { "DATEDIF(DATE(2000,5,20),DATE(2026,5,19),\"YM\")", "11" },
        { "DATEDIF(DATE(2000,5,20),DATE(2026,5,19),\"MD\")", "29" },
        { "NETWORKDAYS(DATE(2026,12,21),DATE(2027,1,3))", "10" },
        { "TEXT(WORKDAY(DATE(2026,12,24),3),\"yyyy-mm-dd\")", "2026-12-29" }, { "HOUR(TIME(13,45,10))", "13" },
        { "MINUTE(\"13:45\")", "45" }, { "SECOND(TIME(13,45,10))", "10" }, { "DATEVALUE(\"2026-12-24\")", "46380" },
        { "YEARFRAC(DATE(2024,1,1),DATE(2024,7,1))", "0.5" }, { "DATE(1900,1,1)", "1" }, { "DATE(1900,3,1)", "61" },
        { "TODAY()=INT(NOW())", "TRUE" }, { "ROUND(PMT(0.05/12,360,200000),2)", "-1073.64" },
        { "ROUND(CUMIPMT(0.09/12,360,125000,13,24,0),2)", "-11135.23" },
        { "ROUND(CUMPRINC(0.09/12,360,125000,13,24,0),2)", "-934.11" },
        { "ROUND(CUMIPMT(0.09/12,360,125000,1,1,0),1)", "-937.5" }, { "ROUND(FV(0.06/12,120,-100),2)", "16387.93" },
        { "ROUND(PV(0.08/12,240,500),2)", "-59777.15" }, { "ROUND(NPER(0.01,-100,1000),4)", "10.5886" },
        { "ROUND(RATE(48,-200,8000)*12,6)", "0.092418" }, { "ROUND(NPV(0.1,-10000,3000,4200,6800),2)", "1188.44" },
        { "ROUND(IRR({-70000,12000,15000,18000,21000,26000}),4)", "0.0866" },
        { "ROUND(IPMT(0.1/12,1,36,8000),2)", "-66.67" }, { "ROUND(PPMT(0.1/12,1,24,2000),2)", "-75.62" },
        { "SLN(30000,7500,10)", "2250" }, { "ROUND(EFFECT(0.0525,4),6)", "0.053543" },
        { "ROUND(NOMINAL(0.053543,4),4)", "0.0525" }, { "SUM(", "#NAME?" }, { "NOSUCH(1)", "#NAME?" },
        { "nothing", "#NAME?" }, { "Nowhere!A1", "#REF!" }, { "'Sheet 1'!H2+1", "21" }, { "SUM({1,2;3,4})", "10" },
        { "INDEX({1,2;3,4},2,1)", "3" }, { "#REF!+1", "#REF!" }, { "COUNT(1/0,2)", "1" }, { "SUM(H1:H3 )", "60" },
        { "SUM(H1:H10 , 1)", "551" }, { "_xlfn.CONCAT(1,2)", "12" }, { "SUBTOTAL(9,H1:H10)", "550" },
        { "H1:H10", "#VALUE!" }, { "SUM(1;2;3)", "6" }, { "IF(TRUE,,5)", "0" }, { "1e3+.5", "1000.5" },
        { "\"\"=G1", "TRUE" }, { "G1=0", "TRUE" }, { "SUMIF(C2:C6,\">\"&AVERAGE(C2:C6))", "97" } };
    for (int i = 0; i < LEN(T); i++) want(T[i][0], T[i][1]);
    form(1234.5, "#,##0.00", "1,234.50");
    form(-1234.5, "#,##0.00;(#,##0.00)", "(1,234.50)");
    form(0.1234, "0.0%", "12.3%");
    form(0, "0.00", "0.00");
    form(1234567.891, "#,##0", "1,234,568");
    form(5, "000", "005");
    form(0.5, "#.##", ".5");
    form(12, "#.##", "12.");
    form(1.5, "# ?/?", "1 1/2");
    form(0.333, "# ?/?", " 1/3");
    form(12345.678, "0.00E+00", "1.23E+04");
    form(0.00012, "0.0E+00", "1.2E-04");
    form(12.5, "\"€\"#,##0.00", "€12.50");
    form(12.5, "#,##0.00 \"€\"", "12.50 €");
    form(-3, "[Red]0", "-3");
    form(1500000, "0.0,,\" M\"", "1.5 M");
    form(1.005, "0.00", "1.01");
    form(-0.001, "0.00", "0.00");
    form(1e15, "0", "1000000000000000");
    form(4930251234., "000-000-0000", "493-025-1234");
    form(0, "0;-0;\"none\"", "none");
    form(1234, "[>=1000]#,##0;0", "1,234");
    form(12, "[$€-407] #,##0.00", "€ 12.00");
    form(46380, "yyyy-mm-dd", "2026-12-24");
    form(46380, "d mmm yyyy", "24 Dec 2026");
    form(46380.5625, "d/m/yy h:mm", "24/12/26 13:30");
    form(0.5625, "h:mm AM/PM", "1:30 PM");
    form(1.5, "[h]:mm", "36:00");
    form(0.000011574, "h:mm:ss", "0:00:01");
    form(0.75, "h \"o'clock\"", "18 o'clock");
    form(46380, "mmmm", "December");
    form(0.0416666, "[mm]:ss", "60:00");
    form(1 / 3., "General", "0.333333333");
    form(1234567890123., "General", "1.23457E+12");
    form(100, NULL, "100");
    form(0.1 + 0.2, NULL, "0.3");
    form(1e-10, NULL, "1E-10");
    form(-5.5, NULL, "-5.5");
    form(123456.789, NULL, "123456.789");
    type("12", "12", "");
    type("1,234.5", "1234.5", "#,##0.00");
    type("1,234", "1234", "#,##0");
    type("1,5", "1.5", "");
    type("12%", "0.12", "0%");
    type("12.5 %", "0.125", "0.00%");
    type("$1,200", "1200", "\"$\"#,##0");
    type("12.50 €", "12.5", "#,##0.00 \"€\"");
    type("-5", "-5", "");
    type("(5)", "-5", "");
    type("1e3", "1000", "0.00E+00");
    type("2026-12-24", "46380", "yyyy-mm-dd");
    type("24.12.2026", "46380", "dd.mm.yyyy");
    type("24/12/2026", "46380", "dd/mm/yyyy");
    type("24 Dec 2026", "46380", "d mmm yyyy");
    type("Dec 24, 2026", "46380", "d mmm yyyy");
    type("13:30", "0.5625", "h:mm");
    type("1:30 pm", "0.5625", "h:mm AM/PM");
    type("36:00", "1.5", "[h]:mm:ss");
    type("2026-12-24 13:30", "46380.5625", "yyyy-mm-dd h:mm");
    type("31.02.2026", "31.02.2026", "");
    type("true", "TRUE", "");
    type("'12", "12", "");
    type("abc", "abc", "");
    type("1.2.3", "1.2.3", "");
    type("12 apples", "12 apples", "");
    type("0049", "49", "");
    type("1-2", "1-2", "");
    type("#N/A", "#N/A", "");
    type("12:75", "12:75", "");
    shift("A1+$B$2+C$3+$D4", (struct shift){ .kind = SH_COPY, .dr = 2, .dc = 1 }, "B3+$B$2+D$3+$D6");
    shift("SUM(A1:B5)", (struct shift){ .kind = SH_COPY, .dr = -1 }, "SUM(#REF!)");
    shift("SUM(A:B)", (struct shift){ .kind = SH_COPY, .dr = 5, .dc = 2 }, "SUM(C:D)");
    shift("\"A1\"&A1", (struct shift){ .kind = SH_COPY, .dr = 1 }, "\"A1\"&A2");
    shift("SUM(A1:A10)", (struct shift){ .kind = SH_ROWS, .sheet = "S", .here = true, .at = 4, .n = 2 }, "SUM(A1:A12)");
    shift("SUM(A1:A10)+A3", (struct shift){ .kind = SH_ROWS, .sheet = "S", .here = true, .at = 2, .n = -1 },
        "SUM(A1:A9)+#REF!");
    shift("S!A5+T!A5+A5", (struct shift){ .kind = SH_ROWS, .sheet = "S", .at = 0, .n = 1 }, "S!A6+T!A5+A5");
    shift("'My sheet'!A1+B1", (struct shift){ .kind = SH_NAME, .sheet = "My sheet", .to = "New" }, "New!A1+B1");
    shift("B2+C3", (struct shift){ .kind = SH_MOVE, .sheet = "S", .here = true, .g = { 1, 1, 1, 1 }, .dr = 3, .dc = 0 },
        "B5+C3");
    shift("LOG10(A1)", (struct shift){ .kind = SH_COPY, .dr = 1 }, "LOG10(A2)");
}

static void book(void) {
    put_at("J1", "=sum(h1:h3)");
    is("J1", "60");
    put_at("J2", "=J1*2");
    is("J2", "120");
    bk_begin(B);
    put_at("H1", "110");
    is("J2", "320");
    bk_undo(B, false);
    is("J2", "120");
    bk_undo(B, true);
    is("J2", "320");
    bk_undo(B, false);
    put_at("K1", "=K2");
    put_at("K2", "=K1");
    is("K1", "#CIRC!");
    put_at("K2", "5");
    is("K1", "5");
    put_at("L1", "$10.00");
    put_at("L2", "=L1*3");
    is("L2", "$30.00");
    put_at("L3", "=E2+1");
    is("L3", "2020-01-16");
    put_at("L4", "=E3-E2");
    is("L4", "-563");
    put_at("L5", "=SUM(L1:L2");
    is("L5", "$40.00");
    put_at("M1", "Item 1");
    area_fill(B, 0, A("M1"), A("M1:M4"));
    is("M4", "Item 4");
    put_at("N1", "Jan");
    area_fill(B, 0, A("N1"), A("N1:P1"));
    is("P1", "Mar");
    put_at("Q1", "2");
    put_at("Q2", "4");
    area_fill(B, 0, A("Q1:Q2"), A("Q1:Q6"));
    is("Q6", "12");
    put_at("R1", "2026-01-31");
    put_at("R2", "2026-02-28");
    put_at("S1", "2026-01-15");
    put_at("S2", "2026-02-15");
    area_fill(B, 0, A("S1:S2"), A("S1:S4"));
    is("S4", "2026-04-15");
    put_at("T1", "=H1*2");
    area_fill(B, 0, A("T1"), A("T1:T5"));
    is("T5", "100");
    int by = 2;
    bool down = true;
    area_sort(B, 0, A("A1:F6"), true, &by, &down, 1);
    is("A2", "Eva");
    is("A6", "Carla");
    is("F2", "FALSE");
    bk_begin(B);
    rows_insert(B, 0, 1, 2);
    is("J1", "60");
    char *s = cell_source(B, 0, 0, 9);
    count++;
    if (strcmp(s, "=SUM(H1:H5)")) {
        bad++;
        printf("BAD  after inserting rows: %s\n", s);
    }
    free(s);
    is("A4", "Eva");
    bk_undo(B, false);
    is("A2", "Eva");
    bk_begin(B);
    cols_insert(B, 0, 0, 1);
    is("B2", "Eva");
    is("K1", "60");
    cols_insert(B, 0, 0, -1);
    is("A2", "Eva");
    is("J1", "60");
    bk_undo(B, false);
    ws_new(B, "Other", 1);
    cell_formula(own_ws(B, 1), 0, 0, "'Sheet 1'!H1+H1");
    cell_type(B, 1, 0, 7, "7");
    B->cur = 1;
    is("A1", "17");
    ws_name(B, 0, "Data");
    is("A1", "17");
    s = cell_source(B, 1, 0, 0);
    count++;
    if (strcmp(s, "=Data!H1+H1")) {
        bad++;
        printf("BAD  after renaming: %s\n", s);
    }
    free(s);
    ws_copy(B, 1);
    B->cur = 2;
    cell_type(B, 2, 0, 7, "1");
    is("A1", "11");
    B->cur = 1;
    is("A1", "17");
    area_carry(B, 1, 3, 3, 0, A("H1"));
    is("A1", "17");
    s = cell_source(B, 1, 0, 0);
    count++;
    if (strcmp(s, "=Other!D4+H1")) {
        bad++;
        printf("BAD  after moving: %s\n", s);
    }
    free(s);
    B->cur = 0;
    is("J1", "50");
    ws_new(B, "Chain", 3);
    struct ws *w = own_ws(B, 3);
    cell_type(B, 3, 0, 0, "1");
    for (int i = 1; i < 60000; i++) {
        char f[40];
        snprintf(f, sizeof(f), "A%d+1", i);
        cell_formula(w, i, 0, f);
    }
    B->cur = 3;
    bk_touch(B);
    double t = now_s();
    is("A60000", "60000");
    w = own_ws(B, 3);
    for (int i = 0; i < 59999; i++) {
        char f[40];
        snprintf(f, sizeof(f), "B%d+1", i + 2);
        cell_formula(w, i, 1, f);
    }
    cell_type(B, 3, 59999, 1, "1");
    is("B1", "60000");
    printf("two chains of 60000 formulas: %.2f s\n", now_s() - t);
    B->cur = 0;
}

// ---- random changes -----------------------------------------------------------------------------
static unsigned seed;

static int rnd(int n) {
    seed = seed * 1103515245 + 12345;
    return (seed >> 8) % n;
}

static u64 look(struct book *b) {  // everything that can be seen, as one number
    u64 h = 1469598103934665603ull;
    char t[300];
    for (int s = 0; s < b->ns; s++) {
        struct ws *w = b->s[s];
        for (const char *p = w->name; *p; p++) h = (h ^ (u8)*p) * 1099511628211ull;
        for (int r = 0; r < w->nrow; r++)
            for (int i = 0; w->row[r] && i < w->row[r]->n; i++) {
                struct wcell *k = &w->row[r]->c[i];
                if (i && k->col <= k[-1].col) {
                    printf("BAD  cells are not in order\n");
                    exit(1);
                }
                if (k->t == V_NONE && !k->xf) continue;
                char *src = cell_source(b, s, r, k->col);
                struct val v;
                cell_text(b, s, r, k->col, t, sizeof(t), NULL, &v);
                h = (h ^ (r * 16384 + k->col) ^ k->xf << 20) * 1099511628211ull;
                for (char *p = src; *p; p++) h = (h ^ (u8)*p) * 1099511628211ull;
                for (char *p = t; *p; p++) h = (h ^ (u8)*p) * 1099511628211ull;
                free(src);
            }
        for (int i = 0; i < w->njoin; i++) h = (h ^ w->join[i].r0 ^ w->join[i].c1 << 9) * 1099511628211ull;
        h = (h ^ w->ncol ^ w->fr << 5) * 1099511628211ull;
    }
    return h;
}

static void agree(struct book *b) {  // the same formulas in a new book must give the same values
    struct book *n = bk_new();
    while (n->ns < b->ns) ws_new(n, NULL, n->ns);
    for (int s = 0; s < b->ns; s++) { snprintf(n->s[s]->name, 64, "~%d", s); }
    for (int s = 0; s < b->ns; s++) snprintf(n->s[s]->name, 64, "%s", b->s[s]->name);
    for (int s = 0; s < b->ns; s++)
        for (int r = 0; r < b->s[s]->nrow; r++)
            for (int i = 0; b->s[s]->row[r] && i < b->s[s]->row[r]->n; i++) {
                struct wcell *k = &b->s[s]->row[r]->c[i];
                if (k->t == V_FORM) cell_formula(n->s[s], r, k->col, k->f->src);
                else if (k->t != V_NONE) {
                    struct val v = { .t = k->t };
                    if (k->t == V_TEXT) v.s = k->s->s;
                    else v.n = k->n;
                    cell_set(n->s[s], r, k->col, v);
                }
            }
    bk_touch(n);
    for (int s = 0; s < b->ns; s++)
        for (int r = 0; r < b->s[s]->nrow; r++)
            for (int i = 0; b->s[s]->row[r] && i < b->s[s]->row[r]->n; i++) {
                int c = b->s[s]->row[r]->c[i].col;
                struct val x = bk_val(b, s, r, c);
                char t[300];
                snprintf(t, sizeof(t), "%s", x.t == V_TEXT ? x.s : "");
                struct val y = bk_val(n, s, r, c);
                if (x.t == V_ERR && y.t == V_ERR) continue;
                if (x.t != y.t || (x.t == V_TEXT ? strcmp(t, y.s) : fabs(x.n - y.n) > 1e-9 * MAX(1, fabs(x.n)))) {
                    char *f = cell_source(b, s, r, c);
                    printf("BAD  %s!%s %s is %d %g %s, computed anew it is %d %g %s\n", b->s[s]->name,
                        area_name((struct area){ r, c, r, c }), f, x.t, x.n, t, y.t, y.n, y.t == V_TEXT ? y.s : "");
                    exit(1);
                }
            }
    bk_free(n);
}

static struct area some(void) {
    int r = rnd(14), c = rnd(8);
    return (struct area){ r, c, r + (rnd(3) ? rnd(4) : 0), c + (rnd(3) ? rnd(3) : 0) };
}

static void random_text(char *o, struct book *b) {
    static const char *const F[] = { "=SUM(%s)", "=%s*2", "=COUNTA(%s)", "=MAX(%s)+1", "=IF(%s>5,\"yes\",\"no\")",
        "=AVERAGE(%s)", "=$A$1+%s", "=IFERROR(%s/A2,0)", "=%s&\"x\"", "=SUMIF(%s,\">3\")", "=INDEX(%s,1,1)" };
    int k = rnd(16);
    if (k < 5) sprintf(o, "%d", rnd(100));
    else if (k == 5) sprintf(o, "Item %d", rnd(9));
    else if (k == 6) strcpy(o, "2026-05-17");
    else if (k == 7) strcpy(o, "12%");
    else if (k == 8) strcpy(o, "");
    else {
        char ref[160];
        struct str s = { 0 };
        if (rnd(4) == 0) put_sheet(&s, b->s[rnd(b->ns)]->name);
        put(&s, area_name(some()), -1);
        snprintf(ref, sizeof(ref), "%s", s.b);
        free(s.b);
        sprintf(o, F[rnd(LEN(F))], ref);
    }
}

static long steps;

static void change(struct book *b) {
    int s = rnd(b->ns);
    struct area g = some();
    char t[300];
    bk_begin(b);
    b->cur = s;
    steps++;
    switch (rnd(17)) {
    case 0: rows_insert(b, s, rnd(14), 1 + rnd(3)); break;
    case 1: rows_insert(b, s, rnd(14), -1 - rnd(2)); break;
    case 2: cols_insert(b, s, rnd(8), 1 + rnd(2)); break;
    case 3: cols_insert(b, s, rnd(8), -1); break;
    case 4: area_clear(b, s, g, rnd(2)); break;
    case 5: {
        struct xf x = { .fl = C_BOLD, .bg = 0xFFFFEE00, .fmt = 0 };
        area_look(b, s, rnd(8) ? g : (struct area){ 0, g.c0, MAXROW - 1, g.c1 }, XF_FL | XF_BG, x, C_BOLD);
        break;
    }
    case 6: {
        struct xf x = { .bc = 0xFF000000 };
        area_look(b, s, g, XF_BORDER, x, rnd(9));
        break;
    }
    case 7: area_join(b, s, g, rnd(2)); break;
    case 8: {
        struct ws *w = b->s[s];
        area_paste(b, rnd(b->ns), rnd(14), rnd(8), w, g, rnd(4));
        break;
    }
    case 9: {
        int to = rnd(b->ns);
        area_carry(b, to, rnd(14), rnd(8), s, g);
        break;
    }
    case 10: {
        struct area to = g;
        if (rnd(2)) to.r1 += 1 + rnd(4);
        else to.c1 += 1 + rnd(3);
        area_fill(b, s, g, to);
        break;
    }
    case 11: {
        int by = g.c0;
        bool d = rnd(2);
        area_sort(b, s, g, rnd(2), &by, &d, 1);
        break;
    }
    case 12:
        if (b->ns < 4) ws_copy(b, s);
        else ws_drop(b, s);
        break;
    case 13:
        snprintf(t, sizeof(t), "Name %d", rnd(20));
        ws_name(b, s, t);
        break;
    case 14: ws_move(b, s, rnd(b->ns)); break;
    default:
        for (int i = 0; i < 4; i++) {
            random_text(t, b);
            cell_type(b, b->cur, rnd(14), rnd(8), t);
        }
    }
}

int main(int c, char **v) {
    B = bk_new();
    known();
    book();
    bk_free(B);
    printf("%d of %d known results\n", count - bad, count);
    if (bad) return 1;
    int s0 = c > 1 ? atoi(v[1]) : 1;
    double until = now_s() + (c > 2 ? atof(v[2]) : 10);
    int books = 0;
    for (seed = s0 * 7919; now_s() < until; books++) {
        struct book *b = bk_new();
        ws_new(b, "Second", 1);
        for (int i = 0; i < 20; i++) {
            char t[300];
            random_text(t, b);
            cell_type(b, rnd(2), rnd(14), rnd(8), t);
        }
        bk_ready(b);
        u64 h[40];
        int n = 5 + rnd(30);
        unsigned keep = seed;
        h[0] = look(b);
        for (int i = 1; i <= n; i++) {
            change(b);
            h[i] = look(b);
            if (getenv("LOUD")) printf("step %d\n", i);
            if (rnd(6) == 0) agree(b);
        }
        agree(b);
        for (int i = n; i > 0; i--) {
            bk_undo(b, false);
            if (look(b) != h[i - 1]) {
                printf("BAD  seed %u: undo of step %d\n", keep, i);
                return 1;
            }
        }
        for (int i = 1; i <= n; i++) {
            bk_undo(b, true);
            if (look(b) != h[i]) {
                printf("BAD  seed %u: redo of step %d\n", keep, i);
                return 1;
            }
        }
        bk_free(b);
    }
    printf("seed %d: %d books, %ld changes, all consistent\n", s0, books, steps);
    return 0;
}
