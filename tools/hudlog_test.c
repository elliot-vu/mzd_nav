/* hudlog_test: naming, parsing, rollover, parts, reopen-after-delete, caps, buffering of src/core/hudlog. */
#define _GNU_SOURCE
#include "hudlog.h"
#include <dirent.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static int64_t g_now = 1797588303LL;   /* 2026-12-18 17:05:03 +07 */
static int64_t fake_clock(void) { return g_now; }

static long fsz(const char *p) { struct stat st; return stat(p, &st) == 0 ? (long)st.st_size : -1; }
static void mkfile(const char *dir, const char *name, size_t n) {
  char p[300]; FILE *f; static char blk[4096];
  snprintf(p, sizeof p, "%s/%s", dir, name);
  f = fopen(p, "wb");
  while (n) { size_t k = n < sizeof blk ? n : sizeof blk; fwrite(blk, 1, k, f); n -= k; }
  fclose(f);
}
static int exists(const char *dir, const char *name) { char p[300]; snprintf(p, sizeof p, "%s/%s", dir, name); return access(p, F_OK) == 0; }

int main(void) {
  char n[HLG_NAME_MAX], pf[HLG_PREFIX_MAX];
  uint32_t d; unsigned pt;
  char dir[] = "/tmp/hudlog_test_XXXXXX";
  char p[300], cur[300], prev[300];
  HudLog *h;
  int i;

  /* naming + UTC+7 rollover at 17:00Z */
  hlg_name(n, sizeof n, "navigation_hud_svc", 1797588303LL, 1); CHECK(!strcmp(n, "navigation_hud_svc_20261218.log"));
  hlg_name(n, sizeof n, "usercfg", 1797613199LL, 1); CHECK(!strcmp(n, "usercfg_20261218.log"));
  hlg_name(n, sizeof n, "usercfg", 1797613200LL, 1); CHECK(!strcmp(n, "usercfg_20261219.log"));
  hlg_name(n, sizeof n, "vmcap", 1798736400LL, 1); CHECK(!strcmp(n, "vmcap_20270101.log"));
  hlg_name(n, sizeof n, "vmcap", 1709139600LL, 1); CHECK(!strcmp(n, "vmcap_20240229.log"));
  hlg_name(n, sizeof n, "lane_loss", 1797588303LL, 3); CHECK(!strcmp(n, "lane_loss_20261218_3.log"));
  hlg_name(n, sizeof n, "lane_loss", 0, 1); CHECK(!strcmp(n, "lane_loss_nodate.log"));
  hlg_name(n, sizeof n, "lane_loss", 1704063600LL, 2); CHECK(!strcmp(n, "lane_loss_nodate_2.log"));
  CHECK(hlg_name_for(n, 8, "usercfg", 20261218u, 1) < 0);
  /* parse */
  CHECK(hlg_parse("navigation_hud_svc_20261218.log", pf, sizeof pf, &d, &pt) && !strcmp(pf, "navigation_hud_svc") && d == 20261218u && pt == 1);
  CHECK(hlg_parse("btle_svc_20261218_12.log", pf, sizeof pf, &d, &pt) && !strcmp(pf, "btle_svc") && pt == 12);
  CHECK(hlg_parse("vmcap_nodate_2.log", pf, sizeof pf, &d, &pt) && !strcmp(pf, "vmcap") && d == 0 && pt == 2);
  CHECK(hlg_parse("vmcap_nodate.log", NULL, 0, &d, &pt) && d == 0 && pt == 1);
  CHECK(!hlg_parse("vmcap.log", pf, sizeof pf, &d, &pt) && !hlg_parse("usercfg_2026121.log", pf, sizeof pf, &d, &pt));
  CHECK(!hlg_parse("usercfg_20261218_1.log", pf, sizeof pf, &d, &pt) && !hlg_parse("usercfg_20261218.txt", pf, sizeof pf, &d, &pt));
  CHECK(!hlg_parse("_20261218.log", pf, sizeof pf, &d, &pt) && !hlg_parse("usercfg_00000000.log", pf, sizeof pf, &d, &pt));
  CHECK(!hlg_parse("usercfg.log.1", pf, sizeof pf, &d, &pt) && !hlg_parse("crash.log", pf, sizeof pf, &d, &pt));
  /* pick oldest (prefix filter, skip current) */
  {
    char names[5][HLG_NAME_MAX]; unsigned char alive[5] = {1, 1, 1, 1, 1};
    strcpy(names[0], "a_20261219.log"); strcpy(names[1], "b_20261201.log"); strcpy(names[2], "a_20261218_2.log");
    strcpy(names[3], "a_20261218.log"); strcpy(names[4], "a_nodate.log");
    CHECK(hlg_pick_oldest((const char (*)[HLG_NAME_MAX])names, alive, 5, NULL, NULL) == 4);
    CHECK(hlg_pick_oldest((const char (*)[HLG_NAME_MAX])names, alive, 5, "a_nodate.log", NULL) == 1);
    CHECK(hlg_pick_oldest((const char (*)[HLG_NAME_MAX])names, alive, 5, "a_nodate.log", "a") == 3);
    alive[3] = 0;
    CHECK(hlg_pick_oldest((const char (*)[HLG_NAME_MAX])names, alive, 5, "a_nodate.log", "a") == 2);
  }

  /* writer on a real dir with fake clock */
  CHECK(mkdtemp(dir) != NULL);
  hlg_set_thread(0);
  hlg_set_clock(fake_clock);
  h = hlg_open(dir, "svc");
  CHECK(h != NULL && hlg_open(dir, "svc") == h);
  hlg_write(h, "line1\n", 6, 0);                       /* first write: flush window elapsed -> written now */
  snprintf(p, sizeof p, "%s/svc_20261218.log", dir);
  CHECK(fsz(p) == 6);
  hlg_write(h, "line2\n", 6, 0);                       /* within 2 s: buffered */
  CHECK(fsz(p) == 6);
  hlg_flush(h, 0); CHECK(fsz(p) == 12);
  /* deleted under us -> reopen creates a new file */
  unlink(p);
  hlg_write(h, "after-delete\n", 13, 1);
  CHECK(fsz(p) == 13);
  /* day rollover 00:00 +07 */
  g_now = 1797613200LL;
  hlg_write(h, "newday\n", 7, 1);
  snprintf(p, sizeof p, "%s/svc_20261219.log", dir);
  CHECK(fsz(p) == 7 && exists(dir, "svc_20261218.log"));
  /* size part rollover */
  {
    char big[1000]; memset(big, 'x', sizeof big); big[999] = '\n';
    for (i = 0; i < 1100; i++) hlg_write(h, big, sizeof big, 0);
    hlg_flush(h, 0);
    hlg_write(h, "x\n", 2, 1);
    CHECK(exists(dir, "svc_20261219_2.log"));
    CHECK(fsz(p) >= (long)HLG_PART_MAX);
  }
  /* invalid clock -> nodate */
  g_now = 0;
  hlg_write(h, "nodate\n", 7, 1);
  CHECK(exists(dir, "svc_nodate.log"));
  g_now = 1797613200LL;
  /* latest path / prev */
  CHECK(hlg_latest_path(dir, "svc", cur, sizeof cur, prev, sizeof prev));
  CHECK(strstr(cur, "svc_20261219_2.log") && strstr(prev, "svc_20261219.log"));
  CHECK(!hlg_latest_path(dir, "none", cur, sizeof cur, NULL, 0));
  /* drop-oldest buffer: lines bigger than half buffer total never block */
  {
    char l[2000]; memset(l, 'y', sizeof l); l[1999] = '\n';
    HudLog *g = hlg_open(dir, "dropper");
    for (i = 0; i < 100; i++) hlg_write(g, l, sizeof l, 0);
    hlg_flush(g, 0);
    CHECK(g != NULL);
  }

  /* caps: per prefix 10 MB (+ budget 1 MB) -> oldest of that prefix first; other prefixes untouched */
  {
    char d2[] = "/tmp/hudlog_test2_XXXXXX";
    CHECK(mkdtemp(d2) != NULL);
    for (i = 1; i <= 11; i++) { char nm[64]; snprintf(nm, sizeof nm, "aaa_202612%02d.log", i); mkfile(d2, nm, 1024 * 1024); }
    mkfile(d2, "bbb_20261201.log", 1024 * 1024);
    CHECK(hlg_evict(d2, "aaa", "aaa_20261211.log", HLG_PART_MAX) == 2);   /* 11 MB -> 9 MB so 9+1 <= 10 */
    CHECK(!exists(d2, "aaa_20261201.log") && !exists(d2, "aaa_20261202.log") && exists(d2, "aaa_20261203.log"));
    CHECK(exists(d2, "bbb_20261201.log") && exists(d2, "aaa_20261211.log"));
    /* total cap 60 MB: oldest across all prefixes */
    for (i = 1; i <= 6; i++) { char nm[64]; snprintf(nm, sizeof nm, "p%d_20261215.log", i); mkfile(d2, nm, 9 * 1024 * 1024); }
    mkfile(d2, "zzz_nodate.log", 1024 * 1024);
    /* total now 9(aaa)+1(bbb)+54+1 = 65 MB */
    CHECK(hlg_evict(d2, "p6", "p6_20261215.log", HLG_PART_MAX) >= 1);
    CHECK(!exists(d2, "zzz_nodate.log"));                     /* nodate = oldest, goes first */
    {   /* sum <= cap - budget */
      DIR *dd = opendir(d2); struct dirent *e; long tot = 0; char q[300];
      while ((e = readdir(dd))) { snprintf(q, sizeof q, "%s/%s", d2, e->d_name); if (e->d_name[0] != '.') tot += fsz(q); }
      closedir(dd);
      CHECK(tot + (long)HLG_PART_MAX <= (long)HLG_TOTAL_CAP);
    }
    /* foreign files are never touched */
    mkfile(d2, "crash.log", 100);
    hlg_evict(d2, "aaa", NULL, 100u * 1024 * 1024);
    CHECK(exists(d2, "crash.log"));
  }
  printf("%d checks, %d failed\n", checks, fails);
  return fails ? 1 : 0;
}
