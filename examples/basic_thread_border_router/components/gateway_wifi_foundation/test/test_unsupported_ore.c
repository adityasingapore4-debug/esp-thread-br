/* Link only the actual Apply reply mapper and its dependencies. This is not
 * BLE delivery or radio qualification. */
#include "../wifi_command_qualification.c"
#include <assert.h>
#include <stdio.h>

bool ble_connection_context_wifi_response_clear(uint32_t ticket)
{
    (void)ticket;
    assert(!"unexpected reply retirement");
    return false;
}
int main(void)
{
    wifi_owner_handoff_t owner={0};
    wifi_owner_apply_result_t apply={.request_id=7,.origin=8,.target=9,
        .reply_ticket=23,.result=WIFI_START_UNSUPPORTED};
    wifi_qualification_reply_t reply;
    start_result(&owner,&apply,&reply);
    assert(reply.result.result_class==OPERATION_RESULT_CLASS_TERMINAL_FAILURE);
    assert(reply.result.domain==OPERATION_RESULT_DOMAIN_ADMISSION && reply.result.code==4);
    assert(reply.ticket==23 && reply.request_id==7 && reply.origin==9 && reply.target==8);
    assert(reply.operation==3 && reply.body_length==0);
    puts("canonical unsupported ORE mapping passed");
    return 0;
}
