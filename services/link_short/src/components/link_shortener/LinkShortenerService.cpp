#include "LinkShortenerService.hpp"

namespace link_shortener {

LinkShortenerService::LinkShortenerService(LinkRepository& repo)
    : repo_(repo), gen_(0)
{}

}  // namespace link_shortener
