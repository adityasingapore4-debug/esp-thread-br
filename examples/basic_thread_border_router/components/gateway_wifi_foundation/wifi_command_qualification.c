#include "wifi_command_qualification.h"
#include "ble_command_adapter.h"
#include "response_profile.h"
#include <string.h>

typedef struct {
    wifi_owner_handoff_t *owner;
    wifi_qualification_reply_t *reply;
    wifi_qualification_submit_t outcome;
} submit_context_t;

static bool set_result(wifi_qualification_reply_t *reply, const operation_context_t *op,
                       operation_result_authority_t authority)
{
    return operation_context_normalize_result(op, authority, &reply->result);
}
static bool submit(const control_frame_parsed_t *frame,
    const command_auth_carrier_t *carrier, ble_carrier_lifetime_t binding,
    uint32_t ticket, operation_context_t *op, void *argument)
{
    submit_context_t *s = argument;
    /* Route strictly by operation; each existing codec enforces exact grammar.
     * Local operations never call the canonical Admin consumer. */
    bool apply = frame->payload_len >= 2u && frame->payload[1] == 3u;
    if (apply ? wifi_owner_submit_apply_with_reply(s->owner,frame,carrier,op,binding,ticket)
              : wifi_owner_submit_local(s->owner,frame,op,binding,ticket)) {
        s->outcome = WIFI_QUALIFICATION_QUEUED;
        return true;
    }
    *s->reply = (wifi_qualification_reply_t){
        .ticket = ticket, .origin = frame->target, .target = frame->origin,
        .request_id = frame->request_id,
    };
    if (!set_result(s->reply, op, OPERATION_RESULT_AUTHORITY_ADMISSION)) {
        memset(s->reply, 0, sizeof(*s->reply));
        return false;
    }
    s->outcome = WIFI_QUALIFICATION_REPLY_READY;
    return true;
}

wifi_qualification_submit_t wifi_qualification_apply(wifi_owner_handoff_t *owner,
    uint16_t conn_handle, uint8_t *frame, uint16_t frame_len,
    wifi_qualification_reply_t *immediate)
{
    if (!immediate) return WIFI_QUALIFICATION_REJECTED;
    memset(immediate, 0, sizeof(*immediate));
    if (!owner) return WIFI_QUALIFICATION_REJECTED;
    operation_context_t op;
    operation_context_init(&op);
    submit_context_t s = {.owner = owner, .reply = immediate};
    if (!ble_command_adapter_qualify_wifi_apply(conn_handle, frame, frame_len,
                                               submit, &s, &op))
        return WIFI_QUALIFICATION_REJECTED;
    return s.outcome;
}

static void start_result(wifi_owner_handoff_t *owner, const wifi_owner_apply_result_t *a,
                         wifi_qualification_reply_t *reply)
{
    *reply = (wifi_qualification_reply_t){
        .ticket = a->reply_ticket, .origin = a->target, .target = a->origin,
        .request_id = a->request_id, .operation = 3u,
    };
    if (!reply->ticket) return;
    operation_context_t op;
    operation_context_init(&op);
    operation_result_authority_t authority = OPERATION_RESULT_AUTHORITY_SERVICE;
    switch (a->result) {
    case WIFI_START_ACCEPTED: {
        wifi_response_t response;
        size_t length = 0;
        if (wifi_tx_project(owner->tx, 3u, &response) && response.phase == 1u &&
            wifi_response_encode(&response, reply->body, sizeof(reply->body), &length) &&
            length == 28u) {
            op.service = OPERATION_SERVICE_STATUS_SUCCESS;
            reply->body_length = (uint16_t)length;
        } else op.service = OPERATION_SERVICE_STATUS_INTERNAL_FAILURE;
        break;
    }
    case WIFI_START_BUSY:
        authority = OPERATION_RESULT_AUTHORITY_ADMISSION;
        op.admission = OPERATION_ADMISSION_STATUS_REJECTED_BUSY;
        break;
    case WIFI_START_UNAUTHORIZED:
        authority = OPERATION_RESULT_AUTHORITY_ADMISSION;
        op.admission = OPERATION_ADMISSION_STATUS_AUTHORIZATION_FAILED;
        break;
    case WIFI_START_UNSUPPORTED:
        authority = OPERATION_RESULT_AUTHORITY_ADMISSION;
        op.admission = OPERATION_ADMISSION_STATUS_UNSUPPORTED;
        break;
    case WIFI_START_DUPLICATE:
        /* A rejected duplicate must not be represented as canonical
         * SERVICE_DUPLICATE success with a missing Apply body. */
    case WIFI_START_INVALID:
    case WIFI_START_GENERATION_EXHAUSTED:
        op.service = OPERATION_SERVICE_STATUS_VALIDATION_FAILED;
        break;
    case WIFI_START_UNAVAILABLE:
    default:
        op.service = OPERATION_SERVICE_STATUS_INTERNAL_FAILURE;
        break;
    }
    if (!set_result(reply, &op, authority)) wifi_qualification_reply_discard(reply);
}

wifi_owner_step_t wifi_qualification_step(wifi_owner_handoff_t *owner,
    wifi_qualification_reply_t *reply)
{
    if (!owner || !reply) return WIFI_OWNER_STEP_BLOCKED;
    memset(reply, 0, sizeof(*reply));
    wifi_owner_apply_result_t apply;
    wifi_owner_step_t step = wifi_owner_handoff_step_with_local(owner, &apply, reply);
    if (step == WIFI_OWNER_STEP_APPLY) start_result(owner, &apply, reply);
    return step;
}

void wifi_qualification_reply_discard(wifi_qualification_reply_t *reply)
{
    if (!reply) return;
    if (reply->ticket) (void)ble_connection_context_wifi_response_clear(reply->ticket);
    memset(reply, 0, sizeof(*reply));
}

bool wifi_qualification_reply_submit(wifi_qualification_reply_t *reply)
{
    if (!reply || !reply->ticket) return false;
    /* Terminal success is the request outcome; the body can be PENDING.
     * A terminal failure has no body. No new ORE codes or manual framing. */
    bool sent = false;
    uint8_t frame[CONTROL_FRAME_HEADER_SIZE + OPERATION_RESULT_ENVELOPE_SIZE + WIFI_QUALIFICATION_BODY_MAX];
    response_profile_t profile;
    control_frame_payload_writer_t *writer;
    uint16_t offset = 0u;
    response_route_t route = {.kind = RESPONSE_ROUTE_BLE,
                              .ble_affinity_ticket = reply->ticket};
    bool body_valid = reply->body_length >= 4u &&
        reply->body_length <= sizeof(reply->body) &&
        reply->body[0] == 1u && reply->body[1] == reply->operation &&
        ((reply->operation == 1u && reply->body_length >= 12u &&
          reply->body_length <= 44u && reply->body_length == 12u + reply->body[11]) ||
         (reply->operation == 2u && reply->body_length >= 8u) ||
         (reply->operation >= 3u && reply->operation <= 5u && reply->body_length == 28u));
    bool valid = reply->result.result_class == OPERATION_RESULT_CLASS_TERMINAL_SUCCESS
        ? body_valid
        : reply->result.result_class == OPERATION_RESULT_CLASS_TERMINAL_FAILURE &&
          reply->body_length == 0u;
    if (valid && response_profile_begin(&profile, frame, sizeof(frame),
            reply->origin, reply->target, CMD_GATEWAY_WIFI, 0u, 0u, reply->request_id) &&
        response_profile_set_response_route(&profile, &route) &&
        response_profile_write_operation_result(&profile, &reply->result, &offset) &&
        response_profile_payload_writer(&profile, &writer) &&
        reply->body_length <= writer->capacity) {
        if (reply->body_length) memcpy(writer->data, reply->body, reply->body_length);
        sent = response_profile_submit(&profile, (uint16_t)(offset + reply->body_length));
    }
    /* Failed fragmentation or stale delivery retires only this ticket.
     * No retry can claim a new request with the same wire correlation. */
    wifi_qualification_reply_discard(reply);
    return sent;
}
