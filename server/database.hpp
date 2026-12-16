#pragma once
#include <array>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <sodium.h>
#include <sstream>
#include <stdexcept>
#include <string>

namespace storage {
using namespace std;

// Ключ хранится отдельно от данных. Каждый снимок получает новый случайный nonce.
class Database {
    array<unsigned char, crypto_secretbox_KEYBYTES> key_{};

  public:
    explicit Database(const string &key_file) {
        if (sodium_init() < 0) throw runtime_error("Cannot initialize libsodium");
        ifstream input(key_file, ios::binary);
        input.read(reinterpret_cast<char *>(key_.data()), key_.size());
        if (!input || input.peek() != EOF) throw runtime_error("Key file must contain 32 bytes");
    }
    ~Database() { sodium_memzero(key_.data(), key_.size()); }
    string read(const string &path) const {
        if (!filesystem::exists(path)) {
            // Если сервер остановился между двумя переименованиями файлов,
            // на месте основной базы ничего нет, но предыдущий снимок остался в .bak.
            if (filesystem::exists(path + ".bak"))
                filesystem::copy_file(path + ".bak", path);
            else
                return {};
        }
        ifstream input(path, ios::binary);
        if (!input) throw runtime_error("Cannot open database");
        string data((istreambuf_iterator<char>(input)), {});
        constexpr size_t header = crypto_secretbox_NONCEBYTES;
        if (!input.eof() && input.fail()) throw runtime_error("Cannot read database");
        if (data.size() < header + crypto_secretbox_MACBYTES)
            throw runtime_error("Invalid database");
        string plain(data.size() - header - crypto_secretbox_MACBYTES, '\0');
        // Первые байты содержат nonce. Проверяем целостность оставшейся части
        // при расшифровке, до разбора записей базы.
        if (crypto_secretbox_open_easy(
                reinterpret_cast<unsigned char *>(plain.data()),
                reinterpret_cast<const unsigned char *>(data.data() + header), data.size() - header,
                reinterpret_cast<const unsigned char *>(data.data()), key_.data()))
            throw runtime_error("Wrong key or damaged database");
        return plain;
    }
    void write(const string &path, const string &plain) const {
        string data(crypto_secretbox_NONCEBYTES + crypto_secretbox_MACBYTES + plain.size(), '\0');
        auto bytes = reinterpret_cast<unsigned char *>(data.data());
        randombytes_buf(bytes, crypto_secretbox_NONCEBYTES);
        crypto_secretbox_easy(bytes + crypto_secretbox_NONCEBYTES,
                              reinterpret_cast<const unsigned char *>(plain.data()), plain.size(),
                              bytes, key_.data());
        ofstream out(path + ".tmp", ios::binary | ios::trunc);
        out.write(data.data(), data.size());
        out.close();
        if (!out) throw runtime_error("Cannot write database");
        // На Windows rename не заменяет существующий файл: сохраняем предыдущий снимок.
        auto backup = path + ".bak";
        if (filesystem::exists(path)) {
            filesystem::copy_file(path, backup, filesystem::copy_options::overwrite_existing);
            filesystem::remove(path);
        }
        filesystem::rename(path + ".tmp", path);
    }
};
class Accounts {
    Database &db_;
    string path_;
    map<string, string> hashes_;

  public:
    Accounts(Database &db, const string &path) : db_(db), path_(path) {
        istringstream input(db_.read(path));
        string name, hash;
        while (input >> quoted(name) >> quoted(hash))
            hashes_.emplace(name, hash);
        if (!input.eof()) throw runtime_error("Invalid accounts database");
    }
    bool exists(const string &name) const { return hashes_.count(name) != 0; }
    bool authenticate(const string &name, const string &password, bool signup) {
        if (name.empty() || name.size() > 24 || password.size() < 8 || password.size() > 128)
            return false;
        for (unsigned char c : name)
            if (c < 32 || c == 127) return false;
        auto found = hashes_.find(name);
        // В строке хеша уже есть соль и параметры Argon2id. При входе
        // библиотека берёт их из сохранённой записи.
        if (!signup)
            return found != hashes_.end() &&
                   crypto_pwhash_str_verify(found->second.c_str(), password.data(),
                                            password.size()) == 0;
        if (found != hashes_.end()) return false;
        char hash[crypto_pwhash_STRBYTES];
        if (crypto_pwhash_str_alg(hash, password.data(), password.size(),
                                  crypto_pwhash_OPSLIMIT_INTERACTIVE,
                                  crypto_pwhash_MEMLIMIT_INTERACTIVE, crypto_pwhash_ALG_ARGON2ID13))
            throw runtime_error("Cannot hash password");
        // Собираем новый список отдельно. Аккаунт появится в памяти сервера
        // только после успешной записи на диск.
        auto updated = hashes_;
        updated[name] = hash;
        ostringstream out;
        for (const auto &[login, value] : updated)
            out << quoted(login) << ' ' << quoted(value) << '\n';
        db_.write(path_, out.str());
        hashes_ = std::move(updated);
        return true;
    }
};
} // namespace storage
