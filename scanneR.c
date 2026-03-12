#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <ifaddrs.h>
#include <netdb.h>
#include <pthread.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <fcntl.h>

#define MAX_ADRESSES_IP 256
#define NOMBRE_THREADS 8

typedef struct {
    char base_reseau[16];
    int debut;
    int fin;
} DonneesThread;

// Fonction pour obtenir l'adresse IP locale de la machine
void obtenir_ip_locale(char *adresse_ip_buffer) {
    struct ifaddrs *interfaces, *interface;
    int famille, statut;
    char hote[NI_MAXHOST];

    if (getifaddrs(&interfaces) == -1) {
        perror("Erreur lors de l'obtention des interfaces");
        exit(EXIT_FAILURE);
    }

    for (interface = interfaces; interface != NULL; interface = interface->ifa_next) {
        if (interface->ifa_addr == NULL)
            continue;

        famille = interface->ifa_addr->sa_family;

        if (famille == AF_INET) {  // Pour les adresses IPv4
            statut = getnameinfo(interface->ifa_addr, sizeof(struct sockaddr_in),
                                 hote, NI_MAXHOST, NULL, 0, NI_NUMERICHOST);
            if (statut != 0) {
                printf("Erreur getnameinfo(): %s\n", gai_strerror(statut));
                exit(EXIT_FAILURE);
            }
            if (strcmp(interface->ifa_name, "lo") != 0) {  // Ignorer l'interface loopback
                strncpy(adresse_ip_buffer, hote, INET_ADDRSTRLEN);
                adresse_ip_buffer[INET_ADDRSTRLEN - 1] = '\0';  // Assurer la terminaison
                break;
            }
        }
    }

    freeifaddrs(interfaces);
}

// Fonction pour obtenir le MAC local de la machine
void obtenir_mac_locale(char *mac_buffer) {
    struct ifreq ifr;
    int sockfd = socket(AF_INET, SOCK_DGRAM, 0);
    if (sockfd == -1) {
        perror("Erreur lors de l'ouverture du socket");
        exit(EXIT_FAILURE);
    }

    // Nom de l'interface (par exemple, "eth0" ou "wlan0")
    strncpy(ifr.ifr_name, "eth0", IFNAMSIZ-1); // Assurez-vous que c'est la bonne interface
    if (ioctl(sockfd, SIOCGIFHWADDR, &ifr) == -1) {
        perror("Erreur lors de l'obtention de l'adresse MAC");
        close(sockfd);
        exit(EXIT_FAILURE);
    }

    unsigned char *mac = (unsigned char *)ifr.ifr_hwaddr.sa_data;
    snprintf(mac_buffer, 18, "%02x:%02x:%02x:%02x:%02x:%02x", 
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    close(sockfd);
}

// Fonction pour obtenir des informations sur un appareil via son adresse IP
void obtenir_informations_appareil(const char *adresse_ip) {
    char commande_ip[128];
    char resultat[256];
    FILE *fp;

    // Vérifier si l'adresse IP est locale
    char adresse_ip_locale[INET_ADDRSTRLEN];
    obtenir_ip_locale(adresse_ip_locale);

    if (strcmp(adresse_ip, adresse_ip_locale) == 0) {
        // Si l'adresse IP est locale, on saute l'affichage
        return;
    }

    // Exécuter la commande ip neigh pour obtenir l'adresse MAC
    snprintf(commande_ip, sizeof(commande_ip), "ip neigh show %s 2>/dev/null", adresse_ip);
    fp = popen(commande_ip, "r");
    if (fp == NULL) {
        perror("Erreur lors de l'exécution de la commande ip neigh");
        return;
    }

    char adresse_mac[18] = "Inconnue";
    int found_mac = 0;

    while (fgets(resultat, sizeof(resultat), fp) != NULL) {
        if (strstr(resultat, adresse_ip)) {
            // Chercher 'lladdr' dans la ligne et extraire l'adresse MAC
            char *mac_pos = strstr(resultat, "lladdr");
            if (mac_pos) {
                sscanf(mac_pos, " lladdr %17s", adresse_mac);  // Extraire l'adresse MAC
                found_mac = 1;
            }
            break;
        }
    }
    pclose(fp);

    if (!found_mac) {
        strncpy(adresse_mac, "Inconnu", sizeof(adresse_mac));
    }

    // Obtenir le nom d'hôte
    struct sockaddr_in sa;
    sa.sin_family = AF_INET;
    inet_pton(AF_INET, adresse_ip, &sa.sin_addr);

    char nom_hote[NI_MAXHOST] = "Inconnu";
    if (getnameinfo((struct sockaddr *)&sa, sizeof(sa), nom_hote, sizeof(nom_hote), NULL, 0, NI_NAMEREQD) != 0) {
        strncpy(nom_hote, "Inconnu", sizeof(nom_hote));
    }

    printf("| %-15s | %-20s | %-17s |\n", adresse_ip, nom_hote, adresse_mac);
    printf("+-----------------+----------------------+-------------------+\n");
}

// Fonction pour envoyer un ping à une adresse IP
int envoyer_ping(const char *adresse_ip) {
    char commande[56];
    snprintf(commande, sizeof(commande), "ping -c 1 -W 1 %s > /dev/null 2>&1", adresse_ip);
    return system(commande) == 0;
}

void *scanner_plage(void *arg) {
    DonneesThread *donnees = (DonneesThread *)arg;
    char adresse_ip_cible[24];  // Taille augmentée pour éviter la troncature

    for (int i = donnees->debut; i <= donnees->fin; i++) {
        snprintf(adresse_ip_cible, sizeof(adresse_ip_cible), "%s%d", donnees->base_reseau, i);

        if (envoyer_ping(adresse_ip_cible)) {
            obtenir_informations_appareil(adresse_ip_cible);
        }

        usleep(10000);  // Délai de 10ms entre chaque ping
    }

    return NULL;
}

int main() {
    char choix;

    do {
        char adresse_ip_locale[INET_ADDRSTRLEN];
        obtenir_ip_locale(adresse_ip_locale);
        printf("Adresse IP locale : %s\n", adresse_ip_locale);

        // Extraire les trois premiers octets de l'adresse IP
        char base_reseau[16];  // Suffisant pour "xxx.xxx.xxx."
        strncpy(base_reseau, adresse_ip_locale, sizeof(base_reseau));
        base_reseau[sizeof(base_reseau) - 1] = '\0';  // Assurer la terminaison
        char *dernier_point = strrchr(base_reseau, '.');
        if (dernier_point != NULL) {
            *(dernier_point + 1) = '\0';
        }

        printf("Scan du réseau %s0/24...\n", base_reseau);

        // Affichage de l'en-tête du tableau
        printf("+-----------------+----------------------+-------------------+\n");
        printf("| Adresse IP      | Nom d'hôte           | Adresse MAC       |\n");
        printf("+-----------------+----------------------+-------------------+\n");

        pthread_t threads[NOMBRE_THREADS];
        DonneesThread donnees_threads[NOMBRE_THREADS];

        int adresses_par_thread = (MAX_ADRESSES_IP - 1) / NOMBRE_THREADS;
        int adresse_debut = 1;

        for (int i = 0; i < NOMBRE_THREADS; i++) {
            donnees_threads[i].debut = adresse_debut;
            donnees_threads[i].fin = (i == NOMBRE_THREADS - 1) ? MAX_ADRESSES_IP - 1 : adresse_debut + adresses_par_thread - 1;
            strncpy(donnees_threads[i].base_reseau, base_reseau, sizeof(donnees_threads[i].base_reseau));

            if (pthread_create(&threads[i], NULL, scanner_plage, &donnees_threads[i]) != 0) {
                perror("Erreur lors de la création du thread");
                exit(EXIT_FAILURE);
            }

            adresse_debut += adresses_par_thread;
        }

        for (int i = 0; i < NOMBRE_THREADS; i++) {
            pthread_join(threads[i], NULL);
        }

        printf("Scan terminé.\n");

        // Demander à l'utilisateur s'il souhaite recommencer ou quitter
        printf("Voulez-vous recommencer le scan ? (o/n) : ");
        scanf(" %c", &choix);

    } while (choix == 'o' || choix == 'O');

    printf("Programme terminé.\n");

    return 0;
}
