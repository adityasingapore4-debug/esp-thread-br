#include "gateway_reset_boot.h"
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>

static int status;
static unsigned reads, resumes, wifi_calls, thread_calls;

int provisioning_v2_reset_boot_status(void) { ++reads; return status; }
static bool wifi(void) { ++wifi_calls; return true; }
static bool thread(void) { ++thread_calls; return true; }
bool system_reset_resume_pending_with_owners(bool (*w)(void), bool (*t)(void))
{
    ++resumes;
    assert(w == wifi && t == thread);
    assert(w() && t());
    return false; /* Even a returning restart cannot enter normal startup. */
}
static void run(int value, bool normal, unsigned expected_resumes)
{
    status=value; reads=resumes=wifi_calls=thread_calls=0;
    assert(gateway_reset_boot_allows_normal(wifi,thread)==normal);
    assert(reads==1 && resumes==expected_resumes);
    assert(wifi_calls==expected_resumes && thread_calls==expected_resumes);
}
int main(void)
{
    run(0,true,0); run(1,false,1); run(-1,false,0); run(2,false,0);
    status=1; reads=resumes=0;
    assert(!gateway_reset_boot_allows_normal(NULL,thread));
    assert(reads==1 && resumes==0);
    puts("PASS gateway reset boot dispatch cases=5");
    return 0;
}
