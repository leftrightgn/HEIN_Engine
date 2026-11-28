#include "pch.h"
#include "Messenger.h"


namespace HEIN
{
std::unique_ptr<HEIN::Messenger> HEIN::Messenger::s_messenger = nullptr;

HEIN::Messenger::Messenger()
    :
    m_elapsedTime{},
    m_objects{},
    m_delayedMessages{}
{
}

HEIN::IObserver* HEIN::Messenger::GetObject(HEIN::ActorID actorID)
{
    std::unordered_map<HEIN::ActorID, std::vector<IObserver*>>::iterator it = m_objects.find(actorID);

    if (it != m_objects.end() && !it->second.empty())
    {
        return it->second.front();
    }
    return nullptr;
}

HEIN::Messenger* HEIN::Messenger::GetInstance()
{
    if (s_isTerminated) return nullptr;
    if (s_messenger == nullptr)
    {
        s_messenger = std::unique_ptr<Messenger>(new Messenger());
    }
    return s_messenger.get();
}

void HEIN::Messenger::DestroyInstance()
{
    s_isTerminated = true;
    s_messenger.reset();
}

void HEIN::Messenger::Dispatch(HEIN::ActorID actorID, Message::MessageID messageID)
{
    if (Messenger* instance = GetInstance())
    {
        instance->Notify(actorID, messageID);
    }
}

void HEIN::Messenger::Register(HEIN::ActorID actorID, IObserver* observer)
{
    if (observer == nullptr) return;
    auto& observers = m_objects[actorID];
    if (std::find(observers.begin(), observers.end(), observer) == observers.end())
    {
        observers.push_back(observer);
    }
}

void HEIN::Messenger::UnRegister(HEIN::ActorID actorID)
{
    m_objects.erase(actorID);
}

void HEIN::Messenger::UnRegisterObserver(IObserver* observer)
{
    if (observer == nullptr) return;
    for (auto it = m_objects.begin(); it != m_objects.end(); )
    {
        auto& vec = it->second;
        vec.erase(std::remove(vec.begin(), vec.end(), observer), vec.end());
        it = vec.empty() ? m_objects.erase(it) : std::next(it);
    }
}

void HEIN::Messenger::ClearDelayedMessages()
{
    m_delayedMessages.clear();
}

void HEIN::Messenger::Reset()
{
    m_objects.clear();
    m_delayedMessages.clear();
    m_elapsedTime = 0.0f;
}

void HEIN::Messenger::Notify(HEIN::ActorID actorID, Message::MessageID messageID)
{
    // Locate the observer list for the given ActorID.
    auto it = m_objects.find(actorID);

    if (it != m_objects.end())
    {
        // Snapshot copy of the observer list to ensure safe iteration even if an observer unregisters during dispatch
        std::vector<IObserver*> observersSnapshot = it->second;
        for (IObserver* obs : observersSnapshot)
        {
            if (obs == nullptr) continue;
            // Confirm the observer is still registered before dispatching
            auto checkIt = m_objects.find(actorID);
            if (checkIt != m_objects.end())
            {
                const auto& currentVec = checkIt->second;
                if (std::find(currentVec.begin(), currentVec.end(), obs) != currentVec.end())
                {
                    obs->OnMessageAccepted(messageID);
                }
            }
        }
    }
}

void HEIN::Messenger::NotifyAfterDelay(HEIN::ActorID actorID, Message::MessageID messageID, float delaySeconds)
{
    m_delayedMessages.push_back({ actorID, messageID, delaySeconds });
}

void HEIN::Messenger::UpdateDelayedMessage(float elapsedTime)
{
    std::vector<DelayedMessage> readyMessages;

    for (auto it = m_delayedMessages.begin(); it != m_delayedMessages.end();)
    {
        it->delayTime -= elapsedTime;
        if (it->delayTime <= 0.0f)
        {
            readyMessages.push_back(*it);
            it = m_delayedMessages.erase(it);
        }
        else
        {
            ++it;
        }
    }
       
    for (const DelayedMessage& msg : readyMessages)
    {
        Notify(msg.ActorID, msg.messageID);
    }

}

void HEIN::Messenger::Update(float elapsedTime)
{
    m_elapsedTime = elapsedTime;
    UpdateDelayedMessage(elapsedTime);
}


} // namespace HEIN
