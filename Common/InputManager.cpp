#include "pch.h"
#include "InputManager.h"
#include "Camera/CameraController.h"
#include "Framework/GameContext.h"
#include "Message/Message.h"
#include "Message/Messenger.h"

namespace HEIN
{
	void InputManager::InitializeDefaultBindings()
	{
		if (s_bindingsInitialized) return;
		s_bindingsInitialized = true;
		s_actionBindings.clear();

		s_actionBindings[InputAction::MoveForward] = { InputBinding::FromKey(DirectX::Keyboard::Keys::W) };
		s_actionBindings[InputAction::MoveBackward] = { InputBinding::FromKey(DirectX::Keyboard::Keys::S) };
		s_actionBindings[InputAction::MoveLeft] = { InputBinding::FromKey(DirectX::Keyboard::Keys::A) };
		s_actionBindings[InputAction::MoveRight] = { InputBinding::FromKey(DirectX::Keyboard::Keys::D) };

		s_actionBindings[InputAction::Attack] = { InputBinding::FromMouse(InputMouseButton::Left) };
		s_actionBindings[InputAction::Block] = { InputBinding::FromMouse(InputMouseButton::Right) };
		s_actionBindings[InputAction::Dodge] = { InputBinding::FromKey(DirectX::Keyboard::Keys::Space) };
		s_actionBindings[InputAction::Jump] = { InputBinding::FromKey(DirectX::Keyboard::Keys::F) };
		s_actionBindings[InputAction::Sprint] = { InputBinding::FromKey(DirectX::Keyboard::Keys::LeftShift) };
		s_actionBindings[InputAction::ToggleModel] = { InputBinding::FromKey(DirectX::Keyboard::Keys::M) };
		s_actionBindings[InputAction::Possess] = { InputBinding::FromKey(DirectX::Keyboard::Keys::Q) };

		s_actionBindings[InputAction::CameraLockOn] = { 
			InputBinding::FromMouse(InputMouseButton::Middle),
			InputBinding::FromKey(DirectX::Keyboard::Keys::Tab)
		};
		s_actionBindings[InputAction::CameraToggleDebug] = { InputBinding::FromKey(DirectX::Keyboard::Keys::Q) };
		s_actionBindings[InputAction::CameraFirstPerson] = { InputBinding::FromKey(DirectX::Keyboard::Keys::P) };
		s_actionBindings[InputAction::CameraThirdPerson] = { InputBinding::FromKey(DirectX::Keyboard::Keys::T) };
		s_actionBindings[InputAction::CameraSpring] = { InputBinding::FromKey(DirectX::Keyboard::Keys::E) };

		s_actionBindings[InputAction::EditorToggle] = { InputBinding::FromKey(DirectX::Keyboard::Keys::F3) };
		s_actionBindings[InputAction::HitboxDebugToggle] = { InputBinding::FromKey(DirectX::Keyboard::Keys::F1) };
		s_actionBindings[InputAction::Escape] = { InputBinding::FromKey(DirectX::Keyboard::Keys::Escape) };

		s_actionBindings[InputAction::CycleSpell] = {
			InputBinding::FromKey(DirectX::Keyboard::Keys::C),
			InputBinding::FromKey(DirectX::Keyboard::Keys::R),
			InputBinding::FromKey(DirectX::Keyboard::Keys::Up)
		};
		s_actionBindings[InputAction::SpellSlot1] = { InputBinding::FromKey(DirectX::Keyboard::Keys::D1) };
		s_actionBindings[InputAction::SpellSlot2] = { InputBinding::FromKey(DirectX::Keyboard::Keys::D2) };
		s_actionBindings[InputAction::SpellSlot3] = { InputBinding::FromKey(DirectX::Keyboard::Keys::D3) };
		s_actionBindings[InputAction::SpellSlot4] = { InputBinding::FromKey(DirectX::Keyboard::Keys::D4) };
	}

	void InputManager::BindAction(InputAction action, DirectX::Keyboard::Keys key)
	{
		InitializeDefaultBindings();
		s_actionBindings[action].push_back(InputBinding::FromKey(key));
	}

	void InputManager::BindAction(InputAction action, InputMouseButton button)
	{
		InitializeDefaultBindings();
		s_actionBindings[action].push_back(InputBinding::FromMouse(button));
	}

	void InputManager::ClearBindings(InputAction action)
	{
		InitializeDefaultBindings();
		s_actionBindings[action].clear();
	}

	bool InputManager::IsActionDown(const GameContext& gameContext, InputAction action)
	{
		InitializeDefaultBindings();
		auto it = s_actionBindings.find(action);
		if (it == s_actionBindings.end()) return false;

		for (const auto& binding : it->second)
		{
			if (binding.key != DirectX::Keyboard::Keys::None)
			{
				if (gameContext.keyboardState.IsKeyDown(binding.key)) return true;
			}
			if (binding.mouseButton != InputMouseButton::None)
			{
				switch (binding.mouseButton)
				{
				case InputMouseButton::Left:   if (gameContext.mouseState.leftButton) return true; break;
				case InputMouseButton::Right:  if (gameContext.mouseState.rightButton) return true; break;
				case InputMouseButton::Middle: if (gameContext.mouseState.middleButton) return true; break;
				default: break;
				}
			}
		}
		return false;
	}

	bool InputManager::WasActionPressed(const GameContext& gameContext, InputAction action)
	{
		InitializeDefaultBindings();
		auto it = s_actionBindings.find(action);
		if (it == s_actionBindings.end()) return false;

		for (const auto& binding : it->second)
		{
			if (binding.key != DirectX::Keyboard::Keys::None)
			{
				if (gameContext.keyboardTracker.IsKeyPressed(binding.key)) return true;
			}
			if (binding.mouseButton != InputMouseButton::None)
			{
				switch (binding.mouseButton)
				{
				case InputMouseButton::Left:
					if (gameContext.mouseButtonTracker.leftButton == DirectX::Mouse::ButtonStateTracker::PRESSED) return true;
					break;
				case InputMouseButton::Right:
					if (gameContext.mouseButtonTracker.rightButton == DirectX::Mouse::ButtonStateTracker::PRESSED) return true;
					break;
				case InputMouseButton::Middle:
					if (gameContext.mouseButtonTracker.middleButton == DirectX::Mouse::ButtonStateTracker::PRESSED) return true;
					break;
				default: break;
				}
			}
		}
		return false;
	}

	bool InputManager::WasActionReleased(const GameContext& gameContext, InputAction action)
	{
		InitializeDefaultBindings();
		auto it = s_actionBindings.find(action);
		if (it == s_actionBindings.end()) return false;

		for (const auto& binding : it->second)
		{
			if (binding.key != DirectX::Keyboard::Keys::None)
			{
				if (gameContext.keyboardTracker.IsKeyReleased(binding.key)) return true;
			}
			if (binding.mouseButton != InputMouseButton::None)
			{
				switch (binding.mouseButton)
				{
				case InputMouseButton::Left:
					if (gameContext.mouseButtonTracker.leftButton == DirectX::Mouse::ButtonStateTracker::RELEASED) return true;
					break;
				case InputMouseButton::Right:
					if (gameContext.mouseButtonTracker.rightButton == DirectX::Mouse::ButtonStateTracker::RELEASED) return true;
					break;
				case InputMouseButton::Middle:
					if (gameContext.mouseButtonTracker.middleButton == DirectX::Mouse::ButtonStateTracker::RELEASED) return true;
					break;
				default: break;
				}
			}
		}
		return false;
	}

	void InputManager::Update(const GameContext& gameContext)
	{
		// Sanitize delta when switching between relative raw input and absolute window coordinates
		if (gameContext.mouseState.positionMode != m_lastPositionMode)
		{
			m_deltaX = 0;
			m_deltaY = 0;
			m_lastMouseX = gameContext.mouseState.x;
			m_lastMouseY = gameContext.mouseState.y;
			m_lastPositionMode = gameContext.mouseState.positionMode;
			return;
		}

		if (gameContext.mouseState.positionMode == DirectX::Mouse::MODE_RELATIVE)
		{
			m_deltaX = gameContext.mouseState.x;
			m_deltaY = gameContext.mouseState.y;
		}
		else
		{
			m_deltaX = gameContext.mouseState.x - m_lastMouseX;
			m_deltaY = gameContext.mouseState.y - m_lastMouseY;
		}
		
		m_lastMouseX = gameContext.mouseState.x;
		m_lastMouseY = gameContext.mouseState.y;
	}

	void InputManager::ResetMouseDelta()
	{
		m_deltaX = 0;
		m_deltaY = 0;
	}

	std::pair<int, int> InputManager::GetMouseDelta()
	{
		return std::make_pair(m_deltaX, m_deltaY);
	}
	
	bool InputManager::IsDebugDrugHeld(const GameContext& gameContext)
	{
		return gameContext.mouseState.leftButton;
	}

	DirectX::SimpleMath::Vector3 InputManager::GetDebugMoveIntent(const GameContext& gameContext)
	{
		DirectX::SimpleMath::Vector3 intent = DirectX::SimpleMath::Vector3::Zero;

		if (IsActionDown(gameContext, InputAction::MoveForward)) intent.z -= 1.0f;
		if (IsActionDown(gameContext, InputAction::MoveBackward)) intent.z += 1.0f;
		if (IsActionDown(gameContext, InputAction::MoveLeft)) intent.x -= 1.0f;
		if (IsActionDown(gameContext, InputAction::MoveRight)) intent.x += 1.0f;
		if (gameContext.keyboardState.Up) intent.y += 1.0f;
		if (gameContext.keyboardState.Down) intent.y -= 1.0f;

		return intent;
	}
	
	bool InputManager::WasCameraSwitchPressed(const GameContext& gameContext, HEIN::CameraType& outType)
	{
		if (WasActionPressed(gameContext, InputAction::CameraThirdPerson))
		{
			outType = HEIN::CameraType::ThirdPerson;
			return true;
		}
		if (WasActionPressed(gameContext, InputAction::CameraFirstPerson))
		{
			outType = HEIN::CameraType::FirstPerson;
			return true;
		}
		if (WasActionPressed(gameContext, InputAction::CameraSpring))
		{
			outType = HEIN::CameraType::Spring;
			return true;
		}
		if (WasActionPressed(gameContext, InputAction::CameraToggleDebug))
		{
			outType = HEIN::CameraType::Debug;
			return true;
		}
		if (WasActionPressed(gameContext, InputAction::CameraLockOn))
		{
			outType = HEIN::CameraType::LockOn;
			return true;
		}
		return false;
	}

	bool InputManager::WasDebugMagnifyPressed(const GameContext& gameContext)
	{
		return gameContext.keyboardTracker.pressed.F2;
	}

	bool InputManager::WasDebugTogglePressed(const GameContext& gameContext)
	{
		return WasActionPressed(gameContext, InputAction::EditorToggle);
	}

	void InputManager::BroadCastPlayerInput(const GameContext& gameContext, HEIN::ActorID playerID)
	{
		Messenger* messenger = Messenger::GetInstance();
		if (!messenger) return;

		bool isMoving = false;

		if (IsActionDown(gameContext, InputAction::MoveForward))
		{
			messenger->Notify(playerID, Message::PLAYER_MOVE_FORWARD);
			isMoving = true;
		}
		if (IsActionDown(gameContext, InputAction::MoveBackward))
		{
			messenger->Notify(playerID, Message::PLAYER_MOVE_BACKWARD);
			isMoving = true;
		}
		if (IsActionDown(gameContext, InputAction::MoveLeft))
		{
			messenger->Notify(playerID, Message::PLAYER_MOVE_LEFT);
			isMoving = true;
		}
		if (IsActionDown(gameContext, InputAction::MoveRight))
		{
			messenger->Notify(playerID, Message::PLAYER_MOVE_RIGHT);
			isMoving = true;
		}

		if (!isMoving)
		{
			messenger->Notify(playerID, Message::PLAYER_STOP_MOVEMENT);
		}

		if (IsActionDown(gameContext, InputAction::Sprint))
		{
			messenger->Notify(playerID, Message::PLAYER_SPRINT_START);
		}
		else
		{
			messenger->Notify(playerID, Message::PLAYER_SPRINT_STOP);
		}

		if (WasActionPressed(gameContext, InputAction::Attack))
		{
			messenger->Notify(playerID, Message::PLAYER_ACTION_ATTACK);
		}

		if (WasActionPressed(gameContext, InputAction::Dodge))
		{
			messenger->Notify(playerID, Message::PLAYER_ACTION_DODGE);
		}

		if (WasActionPressed(gameContext, InputAction::Block))
		{
			messenger->Notify(playerID, Message::PLAYER_ACTION_BLOCK);
		}
		else if (WasActionReleased(gameContext, InputAction::Block))
		{
			messenger->Notify(playerID, Message::PLAYER_STOP_BLOCK);
		}

		if (WasActionPressed(gameContext, InputAction::ToggleModel))
		{
			messenger->Notify(playerID, Message::PLAYER_TOGGLE_MODEL);
		}

		if (WasActionPressed(gameContext, InputAction::Jump))
		{
			messenger->Notify(playerID, Message::PLAYER_ACTION_JUMP);
		}

		// Tap R / Up cycles to next spell; holding >= 0.45s resets directly to Slot 1
		if (WasActionPressed(gameContext, InputAction::CycleSpell))
		{
			m_cycleSpellHoldTimer = 0.0f;
			m_cycleSpellResetFired = false;
		}
		if (IsActionDown(gameContext, InputAction::CycleSpell))
		{
			const float dt = static_cast<float>(gameContext.timer.GetElapsedSeconds());
			m_cycleSpellHoldTimer += (dt > 0.0f && dt < 0.25f) ? dt : 0.016f;
			if (!m_cycleSpellResetFired && m_cycleSpellHoldTimer >= 0.45f)
			{
				m_cycleSpellResetFired = true;
				messenger->Notify(playerID, Message::PLAYER_RESET_SPELL_SLOT);
			}
		}
		if (WasActionReleased(gameContext, InputAction::CycleSpell))
		{
			if (!m_cycleSpellResetFired)
			{
				messenger->Notify(playerID, Message::PLAYER_CYCLE_SPELL);
			}
			m_cycleSpellHoldTimer = 0.0f;
			m_cycleSpellResetFired = false;
		}

		if (WasActionPressed(gameContext, InputAction::SpellSlot1)) messenger->Notify(playerID, Message::PLAYER_SELECT_SPELL_1);
		if (WasActionPressed(gameContext, InputAction::SpellSlot2)) messenger->Notify(playerID, Message::PLAYER_SELECT_SPELL_2);
		if (WasActionPressed(gameContext, InputAction::SpellSlot3)) messenger->Notify(playerID, Message::PLAYER_SELECT_SPELL_3);
		if (WasActionPressed(gameContext, InputAction::SpellSlot4)) messenger->Notify(playerID, Message::PLAYER_SELECT_SPELL_4);
	}
}
