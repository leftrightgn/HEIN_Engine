#pragma once
#include "Message/IObserver.h"
#include "../Common/EngineTypes.h"
#include <memory>
#include <unordered_map>
#include <vector>

namespace HEIN
{
	struct DelayedMessage
	{
		HEIN::ActorID ActorID = HEIN::INVALID_ACTOR_ID;

		Message::MessageID messageID;

		float delayTime;

	};

	/// <summary>
	/// Singleton Publish-Subscribe message bus.
	/// Decouples systems (e.g. input handling from game logic) by allowing 
	/// observers to register for and receive events (messages) without tight coupling.
	/// </summary>
	class Messenger
	{
	private:
	static std::unique_ptr<Messenger> s_messenger;
	inline static bool s_isTerminated = false;

	std::unordered_map<HEIN::ActorID, std::vector<IObserver*>> m_objects;
	float m_elapsedTime;
	std::vector<DelayedMessage> m_delayedMessages;

public:
	IObserver* GetObject(HEIN::ActorID actorID);

	float GetElapsedTime() const { return m_elapsedTime; }

	void SetElapsedTime(const float& elapsedTime) { m_elapsedTime = elapsedTime; }

public:

	static Messenger* GetInstance();

	static void DestroyInstance();
	static void ResetTermination() { s_isTerminated = false; }
	static void Dispatch(HEIN::ActorID actorID, Message::MessageID messageID);

		/// <summary>
		/// Subscribes an observer to receive messages destined for a specific actor.
		/// </summary>
		void Register(HEIN::ActorID actorID, IObserver* observer);

		/// <summary>
		/// Removes all subscribed observers for a specific actor.
		/// </summary>
		void UnRegister(HEIN::ActorID actorID);

		/// <summary>
		/// Removes a specific observer instance across all actor subscriptions.
		/// </summary>
		void UnRegisterObserver(IObserver* observer);

		/// <summary>
		/// Clears any pending delayed messages (e.g. during scene teardown).
		/// </summary>
		void ClearDelayedMessages();

		/// <summary>
		/// Resets all observer registrations and delayed messages on scene reset while keeping the bus active.
		/// </summary>
		void Reset();

		/// <summary>
		/// Immediately broadcasts a message to all observers subscribed to the given actorID.
		/// </summary>
		void Notify(HEIN::ActorID actorID, Message::MessageID messageID);

		void NotifyAfterDelay(HEIN::ActorID actorID, Message::MessageID messageID, float delaySeconds);

		void UpdateDelayedMessage(float elapsedTime);

		void Update(float elapsedTime);

	private:

		Messenger(const Messenger&) = delete;
		Messenger& operator=(const Messenger&) = delete;
		Messenger(Messenger&&) = delete;
		Messenger& operator=(Messenger&&) = delete;

		Messenger();
	};
}

