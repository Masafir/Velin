#pragma once
// Petit serveur HTTP en lecture seule pour le réseau local : la liste des livres et leur téléchargement.
#include <condition_variable>
#include <set>
#include <thread>

#include "core/library.h"

namespace velin {

class Server {
public:
    explicit Server(const Library& library) : library_(library) {}
    ~Server() {
        Stop();
    }
    std::string Start(); // renvoie l'adresse à ouvrir ; lève Error
    void Stop();         // coupe aussi les téléchargements en cours
    bool Running() const {
        return listen_ != ~uintptr_t(0);
    }

private:
    void Accept();
    void Serve(uintptr_t socket);
    const Library& library_;
    uintptr_t listen_ = ~uintptr_t(0);
    std::thread thread_;
    std::mutex mu_;
    std::condition_variable idle_;
    std::set<uintptr_t> clients_;
    std::atomic<bool> stopping_{false};
};

std::string LocalAddress(); // adresse IPv4 du réseau local, vide si aucune

} // namespace velin
