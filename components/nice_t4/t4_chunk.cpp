#include "t4_chunk.h"

namespace esphome {
namespace nice_t4 {

bool ChunkReader::begin(Address to, Address from, uint8_t device, uint8_t reg, const uint8_t *req_data, uint8_t req_len,
                        uint8_t run_op) {
  if (req_len > sizeof(this->req_data_))
    return false;
  this->to_ = to;
  this->from_ = from;
  this->device_ = device;
  this->reg_ = reg;
  this->run_op_ = run_op;
  this->req_len_ = req_len;
  if (req_len)
    memcpy(this->req_data_, req_data, req_len);
  this->offset_ = 0;
  this->size_ = 0;
  this->error_ = Error::NONE;
  this->device_status_ = 0;
  this->state_ = State::CONTINUE;
  return true;
}

Frame ChunkReader::next_request() const {
  return make_dmp(this->to_, this->from_, this->device_, this->reg_, this->run_op_, this->req_data_, this->req_len_,
                  this->offset_);
}

ChunkReader::State ChunkReader::feed(const Frame &resp) {
  if (this->state_ != State::CONTINUE)
    return this->state_;
  DmpResponse r;
  if (!parse_dmp_response(resp, r) || r.device != this->device_ || r.reg != this->reg_) {
    this->error_ = Error::BAD_RESPONSE;
    return this->state_ = State::ERROR;
  }
  if (r.status != status::OK) {
    this->error_ = Error::DEVICE_STATUS;
    this->device_status_ = r.status;
    return this->state_ = State::ERROR;
  }
  if (this->size_ + r.data_len > this->cap_) {
    this->error_ = Error::OVERFLOW;
    return this->state_ = State::ERROR;
  }
  memcpy(this->buf_ + this->size_, r.data, r.data_len);
  this->size_ += r.data_len;
  if (r.fin())
    return this->state_ = State::DONE;
  if (r.next <= this->offset_) {  // защита от зацикливания
    this->error_ = Error::NO_PROGRESS;
    return this->state_ = State::ERROR;
  }
  this->offset_ = r.next;
  return this->state_;
}

}  // namespace nice_t4
}  // namespace esphome
