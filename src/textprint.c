#include "print.h"
#include "charset.h"
#include "winpriv.h"  // win_prefix_title, win_unprefix_title
#include <fcntl.h>
#include <pwd.h>
#include <winnls.h>  // GetOEMCP


static wchar * printer = 0;  // own copy of the name; set while a job is active
static char * pf;
static int pd;
static const wchar BOM = 0xFEFF;
static uint np = 0;
static struct passwd * pw;

static bool
write_all(int fd, const void * data, size_t len)
{
  const char * buf = data;
  while (len) {
    ssize_t n = write(fd, buf, len);
    if (n > 0) {
      buf += n;
      len -= n;
    }
    else if (n < 0 && errno == EINTR)
      continue;
    else
      return false;
  }
  return true;
}

void
printer_start_job(wstring printer_name)
{
  // there is only one set of job variables, so end an active job first
  // (e.g. if the user prints the screen while an application prints)
  printer_finish_job();

  if (!printer_name || !*printer_name)
    return;

  char * tempdir = tmpdir();

  char * user = getenv("USER");
  if (!user)
    user = getenv("USERNAME");
  if (!user) {
    pw = getpwuid(getuid());
    if (pw)
      user = pw->pw_name;
    else
      user = "";
  }

  char pid[11];
  sprintf(pid, "%d", getpid());

  char n[11];
  sprintf(n, "%u", ++np);

  // compose $tempdir/mintty.print.$USER.$$
  char * pref = "mintty-print.";
  pf = asform("%s/%s%s.%s-%s.prn", tempdir, pref, user, pid, n);

  pd = open(pf, O_CREAT | O_TRUNC | O_BINARY | O_WRONLY, 0600);
  if (pd >= 0) {
    win_prefix_title(_W("[Printing...] "));

    printer = wcsdup(printer_name);
    if (!write_all(pd, &BOM, sizeof BOM)) {
      close(pd);
      pd = -1;
      free(printer);
      printer = 0;
      free(pf);
      pf = 0;
      win_unprefix_title(_W("[Printing...] "));
    }
  }
  else {
    free(pf);
    pf = 0;
  }
}

void
printer_wwrite(wchar * wdata, uint len)
{
  if (printer)
    write_all(pd, wdata, len * sizeof(wchar));
}

void
printer_write(char * data, uint len)
{
  if (printer) {
    char * buf = malloc(len + 1);
    for (uint i = 0; i < len; i++) {
      if (data[i])
        buf[i] = data[i];
      else
        buf[i] = ' ';
    }
    buf[len] = '\0';
    wchar * wdata = cs__mbstowcs(buf);
    write_all(pd, wdata, wcslen(wdata) * sizeof(wchar));
    free(buf);
    free(wdata);
  }
}

void
printer_finish_job(void)
{
  if (printer) {
    close(pd);

    // get rid of \ in case tmpdir was derived from %LOCALAPPDATA%
    for (char * fi = pf; *fi; fi++)
      if (*fi == '\\')
        *fi = '/';
    char * wf = path_posix_to_win_a(pf);

    char * pn = cs__wcstoutf(printer);

    strcpy(strchr(pf, '\0') - 4, ".cmd");
    int cmdfile = open(pf, O_CREAT | O_TRUNC | O_BINARY | O_WRONLY, 0700);

    // chcp 65001 tricks Windows into accepting UTF-8 printer and file names
    // but it needs to be restored

    // retrieve current value of `chcp`
    // which is not necessarily the same as GetOEMCP() !
    FILE * chcpcom = popen("$SYSTEMROOT/System32/chcp.com | /bin/sed -e 's,.*:,,' -e 's, ,,'", "r");
    char line[99];
    int chcp = GetOEMCP();  // fallback
    if (chcpcom) {
      if (fgets(line, sizeof line, chcpcom)) {
        int parsed_chcp = atoi(line);
        if (parsed_chcp > 0)
          chcp = parsed_chcp;
      }
      pclose(chcpcom);
    }

    char * cmdformat = "@%%SYSTEMROOT%%\\System32\\chcp 65001 > nul:\r\n@start /min %%SYSTEMROOT%%\\notepad /w /pt \"%s\" \"%s\"\r\n@%%SYSTEMROOT%%\\System32\\chcp %d > nul:";
    char cmd[strlen(cmdformat) - 6 + strlen(wf) + strlen(pn) + 22 + 1];
    sprintf(cmd, cmdformat, wf, pn, chcp);

    bool cmd_ready = cmdfile >= 0 && write_all(cmdfile, cmd, strlen(cmd));
    if (cmdfile >= 0)
      close(cmdfile);

    //printf("system (%s)\n", pf);
    if (cmd_ready)
      system(pf);

    free(wf);
    free(pn);
    free(pf);
    pf = 0;
    free(printer);
    printer = 0;

    win_unprefix_title(_W("[Printing...] "));
  }
}
