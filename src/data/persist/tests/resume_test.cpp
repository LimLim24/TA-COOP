// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// The Resume account: an image written and read back through a bank image,
// a save without the account reading as none and keeping its bytes, and an
// account of another format, a digest that is not one, a blob that does not
// unpack and a block header that claims too much reading as unusable.

#include "check.hpp"

#include "oa/data/persist/save_resume.hpp"
#include "oa/data/persist/squash.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

using namespace oa::data::persist;

namespace {

constexpr const char* description = "Total Annihilation Saved Game";

/// Serializes a bank and reads the image into a fresh bank.
///
/// @param bank the bank written
/// @param[out] read the bank read back
/// @return true when the image wrote and read
bool round_trip(const Bank& bank, Bank& read) {
    ByteImage image{};
    const bool written = bank_write_image(&bank, description, true, &image);
    bool ok = written && bank_read_image(&read, image.data, image.size, nullptr, nullptr, nullptr);
    byte_image_free(&image);
    return ok;
}

/// Starts a bank with the Summary a save begins with.
///
/// @param[out] bank the bank; initialised here
void summary_bank(Bank& bank) {
    bank_init(&bank);
    CHECK(bank_reset(&bank));
    bank_open_account(&bank, "Summary");
    bank_set_int(&bank, "Game Time", 30);
}

/// An image of mostly zero bytes, as a match's tables are.
std::vector<uint8_t> sample_image() {
    std::vector<uint8_t> image(200000, 0);
    for (std::size_t i = 0; i < image.size(); i += 97)
        image[i] = static_cast<uint8_t>(i * 31);
    return image;
}

void image_round_trips() {
    const auto image = sample_image();
    Bank bank;
    summary_bank(bank);
    constexpr uint64_t digest = 0xfedc'ba98'0123'4567;
    CHECK(!save_write_resume(&bank, {}, digest));
    CHECK(save_write_resume(&bank, image, digest));
    Bank read;
    bank_init(&read);
    CHECK(round_trip(bank, read));
    SavedResume loaded{{1, 2, 3}, 9};
    CHECK(save_read_resume(&read, loaded) == ResumeRead::read);
    CHECK(loaded.image == image);
    CHECK(loaded.digest == digest);
    bank_destroy(&read);
    bank_destroy(&bank);
}

void save_without_the_account_reads_none_and_keeps_its_bytes() {
    Bank bank;
    summary_bank(bank);
    Bank read;
    bank_init(&read);
    CHECK(round_trip(bank, read));
    SavedResume loaded{{1}, 9};
    CHECK(save_read_resume(&read, loaded) == ResumeRead::none);
    CHECK(loaded.image.empty() && loaded.digest == 0);
    // Looking for the account leaves the save's bytes as they were.
    ByteImage before{};
    ByteImage after{};
    CHECK(bank_write_image(&bank, description, true, &before));
    CHECK(bank_write_image(&read, description, true, &after));
    CHECK(
        before.size > 0 && before.size == after.size &&
        std::memcmp(before.data, after.data, before.size) == 0
    );
    byte_image_free(&before);
    byte_image_free(&after);
    bank_destroy(&read);
    bank_destroy(&bank);
}

void other_format_reads_unusable() {
    Bank bank;
    summary_bank(bank);
    CHECK(save_write_resume(&bank, sample_image(), 1));
    bank_open_account(&bank, resume_key::account.data());
    bank_set_int(&bank, resume_key::format_version.data(), resume_key::current_format_version + 1);
    SavedResume loaded;
    CHECK(save_read_resume(&bank, loaded) == ResumeRead::unusable);
    CHECK(loaded.image.empty());
    // A digest that is not sixteen hexadecimal digits.
    bank_set_int(&bank, resume_key::format_version.data(), resume_key::current_format_version);
    bank_set_text(&bank, resume_key::digest.data(), "12345");
    CHECK(save_read_resume(&bank, loaded) == ResumeRead::unusable);
    bank_destroy(&bank);
}

/// Writes the account's format and digest, and a blob of the given bytes.
void write_raw(Bank& bank, const uint8_t* bytes, uint32_t size) {
    bank_open_account(&bank, resume_key::account.data());
    bank_set_int(&bank, resume_key::format_version.data(), resume_key::current_format_version);
    bank_set_text(&bank, resume_key::digest.data(), "0123456789abcdef");
    CHECK(bank_find_blob_name(&bank, resume_key::image.data(), true) >= 0);
    bank_open_blob_name(&bank, resume_key::image.data());
    bank_blob_seek(&bank, 0);
    CHECK(bank_blob_write(&bank, bytes, size) == size);
}

void damaged_blobs_read_unusable() {
    // Too short for a block header.
    {
        Bank bank;
        summary_bank(bank);
        const std::array<uint8_t, 4> stub{1, 2, 3, 4};
        write_raw(bank, stub.data(), static_cast<uint32_t>(stub.size()));
        SavedResume loaded;
        CHECK(save_read_resume(&bank, loaded) == ResumeRead::unusable);
        bank_destroy(&bank);
    }
    // A block whose payload was changed fails its checksum.
    {
        const auto image = sample_image();
        uint32_t packed_bytes = squash_bound(static_cast<int32_t>(image.size()), SquashType::zlib);
        std::vector<uint8_t> packed(packed_bytes);
        CHECK(
            squash_pack(
                packed.data(),
                &packed_bytes,
                image.data(),
                static_cast<uint32_t>(image.size()),
                SquashType::zlib,
                false
            ) == SquashStatus::ok
        );
        packed[packed_bytes - 1] ^= 0x5a;
        Bank bank;
        summary_bank(bank);
        write_raw(bank, packed.data(), packed_bytes);
        SavedResume loaded;
        CHECK(save_read_resume(&bank, loaded) == ResumeRead::unusable);
        CHECK(loaded.image.empty());
        bank_destroy(&bank);
    }
    // A header that claims more than an image may hold is refused before
    // anything is allocated for it.
    {
        std::array<uint8_t, squash_header_bytes + 8> block{};
        const uint32_t magic = squash_magic;
        std::memcpy(block.data() + squash_field::magic, &magic, sizeof magic);
        block[squash_field::version] = squash_writer_version;
        block[squash_field::type] = static_cast<uint8_t>(SquashType::zlib);
        const auto claimed = static_cast<uint32_t>(save_resume_most_bytes + 1);
        std::memcpy(block.data() + squash_field::unpacked_size, &claimed, sizeof claimed);
        Bank bank;
        summary_bank(bank);
        write_raw(bank, block.data(), static_cast<uint32_t>(block.size()));
        SavedResume loaded;
        CHECK(save_read_resume(&bank, loaded) == ResumeRead::unusable);
        bank_destroy(&bank);
    }
}

} // namespace

int main() {
    image_round_trips();
    save_without_the_account_reads_none_and_keeps_its_bytes();
    other_format_reads_unusable();
    damaged_blobs_read_unusable();
    return test::finish("persist-resume");
}
